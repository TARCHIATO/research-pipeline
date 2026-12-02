#include "research/build.hpp"
#include "research/native_archive_result.hpp"
#include "research/native_fit.hpp"
#include "research/native_run.hpp"
#include "research/native_trace_result.hpp"
#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <set>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach/mach.h>
#else
#include <sys/resource.h>
#endif
namespace research::native_run {
namespace {
constexpr std::uint64_t header_size = 197, frame_size = 130, reserve_bytes = 512,
                        max_artifact = 16777216;
[[noreturn]] void bad(const char* m) {
    throw JournalError(JournalFailure::corrupt, m);
}
[[noreturn]] void io(const char* m) {
    throw JournalError(JournalFailure::io, std::string(m) + ": " + std::strerror(errno));
}
Digest parse(std::string_view s) {
    if (s.size() != 64)
        bad("run hash size");
    Digest d{};
    for (unsigned i = 0; i < 32; ++i) {
        auto digit = [](char c) {
            return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
        };
        const auto a = digit(s[2 * i]), b = digit(s[2 * i + 1]);
        if (a < 0 || b < 0)
            bad("run hash syntax");
        d[i] = static_cast<std::uint8_t>(16 * a + b);
    }
    return d;
}
void append(std::string& b, Digest d) {
    b.append(reinterpret_cast<const char*>(d.data()), 32);
}
void number(std::string& b, std::uint64_t n) {
    for (unsigned i = 0; i < 8; ++i)
        b.push_back(static_cast<char>((n >> (8 * i)) & 255U));
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            io("run sync");
}
void directory(const std::filesystem::path& p) {
    const auto fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        io("run directory");
    try {
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}
void write_at(int fd, std::string_view b, std::uint64_t offset) {
    std::size_t at{};
    while (at < b.size()) {
        const auto n = ::pwrite(fd, b.data() + at, b.size() - at, static_cast<off_t>(offset + at));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("run write");
        }
        if (!n)
            io("run zero write");
        at += static_cast<std::size_t>(n);
    }
}
std::string read_at(int fd, std::size_t size, std::uint64_t offset) {
    std::string b(size, '\0');
    std::size_t at{};
    while (at < size) {
        const auto n = ::pread(fd, b.data() + at, size - at, static_cast<off_t>(offset + at));
        if (n < 0) {
            if (errno == EINTR)
                continue;
            io("run read");
        }
        if (!n)
            throw JournalError(JournalFailure::truncated, "run EOF");
        at += static_cast<std::size_t>(n);
    }
    return b;
}
std::string header(Digest external, Limits l) {
    std::string b = "RPSE062\n";
    b.append("\1\0\0\0\0", 5);
    append(b, external);
    append(b, parse(source_hash));
    append(b, parse(build_contract_hash));
    append(b, provenance::sha256(contract));
    number(b, l.rss);
    number(b, l.bytes);
    number(b, l.free);
    append(b, provenance::sha256(b));
    if (b.size() != header_size)
        bad("run header internal");
    return b;
}
void model(std::uint32_t slot, std::string_view bytes, Digest dataset = {}, bool wrapped = false) {
    if (bytes.starts_with("RPFI063\n")) {
        if (!wrapped)
            bad("run raw-model API refuses envelope");
        const auto proof = native_training::decode_fit(bytes);
        if (proof.proof.slot != slot || proof.proof.dataset != dataset ||
            proof.proof.source != parse(source_hash) ||
            proof.proof.build != parse(build_contract_hash))
            bad("run fit063 provenance mismatch");
        const auto decoded = learning::decode_model(proof.model);
        if (!decoded || decoded.value.normalizer.count != proof.proof.samples ||
            decoded.value.normalizer.training_until.value != proof.proof.training_until)
            bad("run fit063 model/sample mismatch");
        bytes = proof.model;
    }
    native_forecast::Config c{};
    if (slot >= 3 || bytes.size() > c.model.size())
        bad("run model capacity");
    c.enabled = true;
    c.model_size = static_cast<std::uint16_t>(bytes.size());
    std::copy(bytes.begin(), bytes.end(), c.model.begin());
    (void)native_design::actor_config(4 + 3 * slot, {3000000000000ULL}, c);
}
} // namespace
std::uint64_t peak_rss() {
#ifdef __APPLE__
    mach_task_basic_info_data_t info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (::task_info(::mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info),
                    &count) != KERN_SUCCESS ||
        !info.resident_size_max)
        bad("run RSS unavailable");
    return info.resident_size_max;
#elif defined(__linux__)
    struct rusage info{};
    if (::getrusage(RUSAGE_SELF, &info) != 0 || info.ru_maxrss <= 0)
        bad("run RSS unavailable");
    return static_cast<std::uint64_t>(info.ru_maxrss) * 1024;
#else
    bad("run RSS unsupported platform");
#endif
}
struct Session::Impl final {
    std::filesystem::path root;
    Limits limits{};
    Digest chain{}, external{};
    provenance::Sha256 quote_hash;
    int fd{-1};
    Machine machine{};
    std::unique_ptr<native_campaign::Ledger> ledger;
    std::unique_ptr<native_campaign::Generator> generator;
    std::set<std::string> artifacts;
    std::uint64_t scientific_bytes{}, retained_wal_bytes{}, active_wal_bound{};
    std::string active_wal;
    Case active_wal_case{};
    std::set<std::string> retained_wals;
    bool active_archive{}, poisoned{};
    std::map<std::string, Case> raw_duplicates;
    std::map<std::string, native_trace::Receipt> traces;
    std::uint64_t retained_trace_bytes{}, pending_trace_bytes{};
    std::string active_trace;
    Case active_trace_case{};
    std::uint64_t staging_bytes() const {
        if (active_trace.empty())
            return 0;
        const auto dir = root / "traces" / active_trace;
        if (std::filesystem::is_symlink(dir) || !std::filesystem::is_directory(dir))
            bad("trace067 staging directory");
        std::uint64_t n{};
        for (const auto& e : std::filesystem::directory_iterator(dir)) {
            const auto name = e.path().filename().string();
            if (name == ".DS_Store")
                continue;
            if ((name != "receipt.bin" &&
                 std::find(native_trace::filenames.begin(), native_trace::filenames.end(), name) ==
                     native_trace::filenames.end()) ||
                e.is_symlink() || !e.is_regular_file())
                bad("trace067 staging file");
            const auto bytes = e.file_size();
            if (bytes > native_trace::export_max_bytes ||
                n > native_trace::export_max_bytes - bytes)
                bad("trace067 staging bound");
            n += bytes;
        }
        return n;
    }
    void trace_binding(const native_trace::Receipt& t) const {
        if (t.case_result != machine.committed_artifact(t.id) || t.source != parse(source_hash) ||
            t.build != parse(build_contract_hash) ||
            t.format != provenance::sha256(native_trace::format_contract))
            bad("trace067 case/source/build binding");
    }
    ~Impl() {
        if (fd >= 0)
            ::close(fd);
    }
    std::uint64_t used() const {
        std::uint64_t n = scientific_bytes + retained_wal_bytes + retained_trace_bytes +
                          pending_trace_bytes + staging_bytes();
        if (!active_wal.empty()) {
            const auto p = root / "wal" / active_wal;
            if (std::filesystem::exists(p)) {
                if (std::filesystem::is_symlink(p) || !std::filesystem::is_regular_file(p))
                    bad("run WAL type");
                const auto bytes = std::filesystem::file_size(p);
                if (bytes > active_wal_bound)
                    bad("run WAL capacity");
                n += bytes;
            }
        }
        if (active_archive && !active_wal.empty()) {
            const auto p = root / "wal" / (active_wal + ".z");
            if (std::filesystem::exists(p)) {
                if (std::filesystem::is_symlink(p) || !std::filesystem::is_regular_file(p))
                    bad("run archive type");
                const auto bytes = std::filesystem::file_size(p);
                if (bytes > native_execution::archive_max_bytes)
                    bad("run archive size");
                n += bytes;
            }
        }
        for (const auto& p : {root / "control.bin", root / "tickets/journal.bin"}) {
            if (std::filesystem::exists(p))
                n += std::filesystem::file_size(p);
        }
        return n;
    }
    void terminal() const {
        auto p = machine.state().phase;
        if (poisoned || p == Phase::failed || p == Phase::stopped || p == Phase::awaiting_inference)
            throw JournalError(JournalFailure::poisoned, "run terminal or poisoned");
    }
    void frame(Event e, std::string_view payload = {}) {
        e.sequence = machine.state().sequence + 1;
        auto next = machine;
        if (next.apply(e, payload) != Status::ok)
            bad("run phase transition refused");
        auto b = encode(e);
        append(b, chain);
        const auto next_chain = provenance::sha256(b);
        append(b, next_chain);
        try {
            write_at(fd, b, header_size + machine.state().sequence * frame_size);
            sync(fd);
        } catch (...) {
            poisoned = true;
            throw;
        }
        machine = next;
        chain = next_chain;
    }
    void stop(Digest why) {
        terminal();
        const auto old = machine.state();
        Event e{};
        e.sequence = old.sequence + 1;
        e.kind = Kind::stop;
        e.artifact = why;
        auto preview = machine;
        if (preview.apply(e) != Status::ok)
            bad("run stop command");
        try {
            if (old.pending == 1)
                ledger->fail(old.pending_case, why);
            frame(e);
            generator.reset();
        } catch (...) {
            poisoned = true;
            throw;
        }
    }
    void guard(std::uint64_t planned = 0) {
        terminal();
        const auto current = used();
        std::string_view why;
        if (peak_rss() > limits.rss)
            why = "rss_peak_budget062";
        else if (current > limits.bytes || planned > limits.bytes - current ||
                 reserve_bytes > limits.bytes - current - planned)
            why = "owned_file_budget062";
        else {
            const auto available = std::filesystem::space(root).available;
            if (available < limits.free || planned > available - limits.free)
                why = "free_space_budget062";
        }
        if (!why.empty()) {
            try {
                stop(provenance::sha256(why));
            } catch (...) {
                poisoned = true;
                throw;
            }
            throw JournalError(JournalFailure::poisoned, std::string(why));
        }
    }
    std::string read_artifact(Digest d, std::uint64_t bytes) {
        const auto p = root / "artifacts" / provenance::hex(d);
        if (bytes == 0 || bytes > max_artifact || std::filesystem::is_symlink(p) ||
            !std::filesystem::is_regular_file(p) || std::filesystem::file_size(p) != bytes ||
            native_design::file_hash(p) != d)
            bad("run artifact binding");
        const auto rss = peak_rss();
        if (rss > limits.rss || bytes > limits.rss - rss)
            bad("run replay memory budget");
        const auto f = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
        if (f < 0)
            io("run artifact open");
        try {
            auto b = read_at(f, static_cast<std::size_t>(bytes), 0);
            ::close(f);
            return b;
        } catch (...) {
            ::close(f);
            throw;
        }
    }
    std::uint64_t new_bytes(std::string_view payload) {
        if (payload.empty() || payload.size() > max_artifact)
            bad("run artifact capacity");
        return artifacts.contains(provenance::hex(provenance::sha256(payload))) ? 0
                                                                                : payload.size();
    }
    void save(std::string_view payload) {
        const auto d = provenance::sha256(payload);
        const auto name = provenance::hex(d);
        if (artifacts.contains(name))
            return;
        const auto p = root / "artifacts" / name;
        const auto f =
            ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600);
        if (f < 0)
            io("run artifact exclusive create");
        try {
            write_at(f, payload, 0);
            sync(f);
            ::close(f);
            directory(p.parent_path());
        } catch (...) {
            ::close(f);
            poisoned = true;
            throw;
        }
        artifacts.insert(name);
        scientific_bytes += payload.size();
    }
    void command(Event e, std::string_view payload = {}, bool complete_case = false) {
        terminal();
        e.sequence = machine.state().sequence + 1;
        auto preview = machine;
        if (preview.apply(e, payload) != Status::ok)
            bad("run command phase/shape");
        if (complete_case && (!generator || generator->position() != native_scenario::total))
            bad("run incomplete generator");
        guard(frame_size + (complete_case ? 109 : 0) + (payload.empty() ? 0 : new_bytes(payload)));
        try {
            if (!payload.empty())
                save(payload);
            if (complete_case)
                ledger->complete(e.id, e.artifact);
            frame(e, payload);
            if (complete_case)
                generator.reset();
        } catch (...) {
            poisoned = true;
            throw;
        }
    }
};
Session::Session(const std::filesystem::path& dir, const std::filesystem::path& frozen,
                 Digest external, Limits limits, bool create, native_trace::TraceRecovery* recovery,
                 native_trace::Diagnostics diagnostics)
    : impl_(std::make_unique<Impl>()) {
    auto& x = *impl_;
    if (!valid(limits))
        bad("run invalid limits");
    const auto f = native_design::load(frozen, external);
    if (f.role != native_design::Role::public_fixture)
        throw JournalError(JournalFailure::incompatible, "062 reserved activation unavailable");
    x.external = external;
    x.root = dir;
    x.limits = limits;
    const auto parent = dir.parent_path().empty() ? std::filesystem::path(".") : dir.parent_path();
    if (create) {
        if (peak_rss() > limits.rss || limits.bytes < header_size + 205 + reserve_bytes ||
            (std::filesystem::space(parent).available < limits.free ||
             std::filesystem::space(parent).available - limits.free < header_size + 205))
            bad("run initial resource budget");
        if (!std::filesystem::create_directory(dir))
            io("run new directory required");
        if (::chmod(dir.c_str(), 0700) != 0)
            io("run directory mode");
        if (!std::filesystem::create_directory(dir / "artifacts") ||
            ::chmod((dir / "artifacts").c_str(), 0700) != 0)
            io("run artifacts directory");
        if (!std::filesystem::create_directory(dir / "wal") ||
            ::chmod((dir / "wal").c_str(), 0700) != 0)
            io("run WAL directory");
    }
    if (create && (!std::filesystem::create_directory(dir / "traces") ||
                   ::chmod((dir / "traces").c_str(), 0700) != 0))
        io("trace067 root create");
    if (std::filesystem::exists(dir / "traces") && (std::filesystem::is_symlink(dir / "traces") ||
                                                    !std::filesystem::is_directory(dir / "traces")))
        bad("trace067 root type");
    if (std::filesystem::is_symlink(dir) || !std::filesystem::is_directory(dir) ||
        std::filesystem::is_symlink(dir / "artifacts") ||
        !std::filesystem::is_directory(dir / "artifacts"))
        bad("run directory type");
    if (std::filesystem::exists(dir / "wal") &&
        (std::filesystem::is_symlink(dir / "wal") || !std::filesystem::is_directory(dir / "wal")))
        bad("run WAL directory type");
    for (const auto& e : std::filesystem::directory_iterator(dir))
        if (e.path().filename() != "artifacts" && e.path().filename() != "tickets" &&
            e.path().filename() != "control.bin" && e.path().filename() != "wal" &&
            e.path().filename() != "traces" && e.path().filename() != ".DS_Store")
            bad("run extra root file");
    x.fd = ::open((dir / "control.bin").c_str(),
                  O_RDWR | O_NOFOLLOW | O_CLOEXEC | (create ? (O_CREAT | O_EXCL) : 0), 0600);
    if (x.fd < 0)
        io("run control open");
    if (::flock(x.fd, LOCK_EX | LOCK_NB) != 0)
        io("run lock");
    struct stat st{};
    if (::fstat(x.fd, &st) != 0)
        io("run stat");
    if (!S_ISREG(st.st_mode) || (st.st_mode & 077) != 0 || st.st_nlink != 1 ||
        st.st_uid != ::getuid())
        bad("run control ownership");
    const auto expected = header(external, limits);
    if (create) {
        write_at(x.fd, expected, 0);
        sync(x.fd);
        x.chain = parse(provenance::hex(provenance::sha256(expected.substr(0, 165))));
        x.ledger = native_campaign::Ledger::create_fixture(dir / "tickets", frozen, external);
        directory(dir);
        directory(parent);
    } else {
        if (st.st_size < static_cast<off_t>(header_size))
            throw JournalError(JournalFailure::truncated, "run short header");
        const auto size = static_cast<std::uint64_t>(st.st_size);
        if (size > header_size + 2000 * frame_size || (size - header_size) % frame_size)
            throw JournalError(JournalFailure::truncated, "run partial frame");
        const auto actual = read_at(x.fd, header_size, 0);
        if (actual != expected)
            throw JournalError(JournalFailure::incompatible,
                               "run source/build/limits/header mismatch");
        x.chain = provenance::sha256(actual.substr(0, 165));
        for (std::uint64_t at = header_size; at < size; at += frame_size) {
            const auto b = read_at(x.fd, frame_size, at);
            if (b.substr(66, 32) !=
                    std::string(reinterpret_cast<const char*>(x.chain.data()), 32) ||
                b.substr(98, 32) != std::string(reinterpret_cast<const char*>(
                                                    provenance::sha256(b.substr(0, 98)).data()),
                                                32))
                bad("run frame chain");
            const auto e = decode(b.substr(0, 66));
            std::string payload;
            if (e.kind == Kind::complete || e.kind == Kind::complete_fit) {
                payload = x.read_artifact(e.artifact, e.bytes);
                if (e.kind == Kind::complete_fit)
                    model(e.slot, payload, x.machine.state().training, true);
                if (payload.starts_with("RPEX064\n") || payload.starts_with("RPWX065\n") ||
                    payload.starts_with("RPWZ066\n")) {
                    const bool archived = payload.starts_with("RPWZ066\n");
                    const bool durable = archived || payload.starts_with("RPWX065\n");
                    const auto v =
                        archived  ? native_execution::decode_archive_result(payload).durable.result
                        : durable ? native_execution::decode_wal_result(payload).result
                                  : native_execution::decode_result(payload);
                    if (archived) {
                        const auto a = native_execution::decode_archive_result(payload);
                        const auto name = native_execution::wal_name(a.durable.result.proof.id);
                        native_execution::inspect_archive(dir / "wal" / (name + ".z"), a);
                        if (!x.retained_wals.insert(name + ".z").second)
                            bad("run duplicate archive");
                        x.retained_wal_bytes += a.archive.bytes;
                        if (std::filesystem::exists(dir / "wal" / name)) {
                            native_execution::inspect_wal(dir / "wal" / name, a.durable);
                            if (!x.retained_wals.insert(name).second)
                                bad("run duplicate raw");
                            x.retained_wal_bytes += a.durable.wal.bytes;
                            x.raw_duplicates.emplace(name, a.durable.result.proof.id);
                        }
                    } else if (durable) {
                        const auto w = native_execution::decode_wal_result(payload);
                        const auto name = native_execution::wal_name(w.result.proof.id);
                        native_execution::inspect_wal(dir / "wal" / name, w);
                        if (!x.retained_wals.insert(name).second)
                            bad("run duplicate WAL");
                        x.retained_wal_bytes += w.wal.bytes;
                    }
                    if (v.proof.source != parse(source_hash) ||
                        v.proof.build != parse(build_contract_hash) || v.proof.external != external)
                        bad("run execution replay binding");
                    if (v.proof.fit != Digest{}) {
                        const auto candidate = native_design::candidates()[e.id.candidate - 1];
                        if (v.proof.fit != x.machine.committed_model(candidate.model_slot))
                            bad("run execution replay model");
                    }
                }
                const auto name = provenance::hex(e.artifact);
                if (x.artifacts.insert(name).second)
                    x.scientific_bytes += e.bytes;
            }
            if (x.machine.apply(e, payload) != Status::ok)
                bad("run replay transition");
            x.chain = provenance::sha256(b.substr(0, 98));
        }
        if (x.machine.state().pending)
            bad("run abandoned pending case or fit; no key replay");
        x.ledger = native_campaign::Ledger::open_fixture(dir / "tickets", frozen, external);
        const auto& a = x.machine.state();
        const auto& b = x.ledger->state();
        if (a.issued != b.issued || a.completed != b.completed || b.abandoned || b.pending != 2196)
            bad("run ticket ledger mismatch");
        std::set<std::string> names;
        for (const auto& e : std::filesystem::directory_iterator(dir / "artifacts")) {
            if (e.path().filename() == ".DS_Store")
                continue;
            if (e.is_symlink() || !e.is_regular_file())
                bad("run artifact type");
            names.insert(e.path().filename().string());
        }
        std::set<std::string> wal_names;
        if (std::filesystem::exists(dir / "wal")) {
            if (std::filesystem::is_symlink(dir / "wal") ||
                !std::filesystem::is_directory(dir / "wal"))
                bad("run WAL directory type");
            for (const auto& e : std::filesystem::directory_iterator(dir / "wal")) {
                if (e.path().filename() == ".DS_Store")
                    continue;
                if (e.is_symlink() || !e.is_regular_file())
                    bad("run WAL file type");
                wal_names.insert(e.path().filename().string());
            }
        }
        if (wal_names != x.retained_wals)
            bad("run WAL set mismatch");
        std::vector<native_trace::recovery_detail::Pending> pending_traces;
        if (std::filesystem::exists(dir / "traces")) {
            for (const auto& e : std::filesystem::directory_iterator(dir / "traces")) {
                if (e.path().filename() == ".DS_Store")
                    continue;
                if (e.is_symlink() || !e.is_directory())
                    bad("trace067 retained directory");
                if (e.path().filename().string().ends_with(".pending")) {
                    if (!recovery)
                        bad("trace068 explicit recovery required");
                    if (pending_traces.size() >= 16)
                        bad("trace068 pending count");
                    auto pending = native_trace::recovery_detail::inspect_pending(e.path());
                    if (std::filesystem::exists(dir / "traces" /
                                                native_trace::directory_name(pending.id)))
                        bad("trace068 pending/final collision");
                    const auto hash = x.machine.committed_artifact(pending.id);
                    const auto artifact = dir / "artifacts" / provenance::hex(hash);
                    const auto payload =
                        x.read_artifact(hash, std::filesystem::file_size(artifact));
                    const auto archive = native_execution::decode_archive_result(payload);
                    if (archive.durable.result.proof.id != pending.id)
                        bad("trace068 case identity");
                    if (pending.receipt.size() == native_trace::receipt_bytes)
                        x.trace_binding(native_trace::decode_receipt(pending.receipt));
                    if (pending.bytes > native_trace::retained_max_bytes - x.pending_trace_bytes)
                        bad("trace068 pending budget");
                    x.pending_trace_bytes += pending.bytes;
                    pending_traces.push_back(std::move(pending));
                    continue;
                }
                const auto receipt = e.path() / "receipt.bin";
                if (std::filesystem::is_symlink(receipt) ||
                    !std::filesystem::is_regular_file(receipt) ||
                    std::filesystem::file_size(receipt) != native_trace::receipt_bytes)
                    bad("trace067 receipt file");
                int receipt_fd = ::open(receipt.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
                if (receipt_fd < 0)
                    io("trace067 receipt open");
                std::string bytes;
                try {
                    bytes = read_at(receipt_fd, native_trace::receipt_bytes, 0);
                    ::close(receipt_fd);
                } catch (...) {
                    ::close(receipt_fd);
                    throw;
                }
                const auto t = native_trace::decode_receipt(bytes);
                if (e.path().filename() != native_trace::directory_name(t.id))
                    bad("trace067 pending or unexpected directory");
                x.trace_binding(t);
                native_trace::inspect_export(e.path(), t);
                const auto n = native_trace::physical_bytes(t);
                if (n > native_trace::retained_max_bytes - x.retained_trace_bytes ||
                    !x.traces.emplace(e.path().filename().string(), t).second)
                    bad("trace067 retained bound");
                x.retained_trace_bytes += n;
            }
        }
        if (names != x.artifacts || x.used() > limits.bytes ||
            x.pending_trace_bytes > native_trace::retained_max_bytes - x.retained_trace_bytes)
            bad("run artifact set or quota");
        if (recovery) {
            // Never append a stop/control event in recovery: validate everything before deletion.
            const auto owned = x.used();
            if (peak_rss() > limits.rss || owned > limits.bytes ||
                reserve_bytes > limits.bytes - owned ||
                std::filesystem::space(dir).available < limits.free)
                bad("trace068 recovery resource budget");
            for (const auto& pending : pending_traces) {
                native_trace::recovery_detail::Storage::discard(pending, *recovery, diagnostics);
                x.pending_trace_bytes -= pending.bytes;
            }
        }
    }
}
Session::~Session() = default;
std::unique_ptr<Session> Session::recover_trace_exports_fixture(
    const std::filesystem::path& d, const std::filesystem::path& f, Digest e,
    native_trace::TraceRecovery& report, Limits l, native_trace::Diagnostics diag) {
    report = {};
    return std::unique_ptr<Session>(new Session(d, f, e, l, false, &report, diag));
}

std::unique_ptr<Session> Session::create_fixture(const std::filesystem::path& d,
                                                 const std::filesystem::path& f, Digest e,
                                                 Limits l) {
    return std::unique_ptr<Session>(new Session(d, f, e, l, true));
}
std::unique_ptr<Session> Session::open_fixture(const std::filesystem::path& d,
                                               const std::filesystem::path& f, Digest e, Limits l) {
    return std::unique_ptr<Session>(new Session(d, f, e, l, false));
}
void Session::begin_train() {
    Event e{};
    e.kind = Kind::begin;
    impl_->command(e);
}
void Session::issue(Case c) {
    auto& x = *impl_;
    x.terminal();
    if (!x.active_wal.empty() && c != x.active_wal_case)
        bad("run WAL ticket mismatch");
    Event e{};
    e.kind = Kind::issue;
    e.id = c;
    e.sequence = x.machine.state().sequence + 1;
    auto preview = x.machine;
    if (preview.apply(e) != Status::ok)
        bad("run issue phase");
    x.guard(frame_size + 109);
    x.frame(e);
    x.quote_hash = provenance::Sha256{};
    try {
        auto ticket = x.ledger->issue(c);
        x.generator = std::make_unique<native_campaign::Generator>(std::move(ticket));
    } catch (...) {
        x.poisoned = true;
        throw;
    }
}
Result<native_scenario::Quote> Session::next() {
    auto& x = *impl_;
    x.terminal();
    if (!x.generator || x.machine.state().pending != 1)
        bad("run no active generator");
    if (x.generator->position() % 256 == 0)
        x.guard();
    const auto q = x.generator->next();
    if (q) {
        const auto b = native_scenario::encode(q.value);
        if (!b || x.quote_hash.update({reinterpret_cast<const std::uint8_t*>(b.value.bytes.data()),
                                       b.value.size}) != Status::ok)
            bad("run quote commitment");
    }
    if (!q && q.status != Status::unavailable)
        x.stop(provenance::sha256("generator_failure062"));
    return q;
}
native_scenario::Truth Session::evaluator_truth() const {
    if (!impl_->generator)
        bad("run truth without generator");
    return impl_->generator->evaluator_truth();
}
void Session::complete_train(Case c, std::string_view data) {
    if (c.cohort != Cohort::train)
        bad("run not training");
    Event e{};
    e.kind = Kind::complete;
    e.id = c;
    e.artifact = provenance::sha256(data);
    e.bytes = data.size();
    impl_->command(e, data, true);
}
void Session::seal_training() {
    Event e{};
    e.kind = Kind::seal_train;
    e.artifact = impl_->machine.training_bundle();
    impl_->command(e);
}
void Session::issue_fit(std::uint32_t slot) {
    Event e{};
    e.kind = Kind::issue_fit;
    e.slot = slot;
    e.artifact = impl_->machine.state().training;
    impl_->command(e);
}
void Session::complete_fit(std::uint32_t slot, std::span<const std::byte> bytes) {
    std::string_view data{reinterpret_cast<const char*>(bytes.data()), bytes.size()};
    model(slot, data);
    Event e{};
    e.kind = Kind::complete_fit;
    e.slot = slot;
    e.artifact = provenance::sha256(data);
    e.bytes = bytes.size();
    impl_->command(e, data);
}
void Session::complete_fit_verified(std::uint32_t slot, const native_training::Fitted& fitted) {
    const auto bytes = fitted.bytes();
    model(slot, bytes, impl_->machine.state().training, true);
    Event e{};
    e.kind = Kind::complete_fit;
    e.slot = slot;
    e.artifact = provenance::sha256(bytes);
    e.bytes = bytes.size();
    impl_->command(e, bytes);
}
std::string Session::committed_train(Case c) {
    if (c.cohort != Cohort::train)
        bad("run read training cohort only");
    impl_->guard();
    const auto d = impl_->machine.committed_artifact(c);
    const auto p = impl_->root / "artifacts" / provenance::hex(d);
    return impl_->read_artifact(d, std::filesystem::file_size(p));
}
void Session::begin_validation_verified() {
    impl_->guard();
    Digest rows{};
    std::uint64_t until{};
    for (unsigned slot = 0; slot < 3; ++slot) {
        const auto d = impl_->machine.committed_model(slot);
        const auto p = impl_->root / "artifacts" / provenance::hex(d);
        const auto bytes = impl_->read_artifact(d, std::filesystem::file_size(p));
        if (!bytes.starts_with("RPFI063\n"))
            bad("run verified validation requires fit063 envelope");
        model(slot, bytes, impl_->machine.state().training, true);
        const auto proof = native_training::decode_fit(bytes).proof;
        if (slot && (proof.rows != rows || proof.training_until != until))
            bad("run fit063 inconsistent training rows");
        rows = proof.rows;
        until = proof.training_until;
    }
    begin_validation();
}
void Session::begin_validation() {
    Event e{};
    e.kind = Kind::validation;
    e.artifact = impl_->machine.model_bundle();
    impl_->command(e);
}
Digest Session::source_commitment() const {
    if (!impl_->generator || impl_->generator->position() != native_scenario::total)
        bad("run incomplete source commitment");
    return impl_->quote_hash.finish();
}
Digest Session::commitment() const noexcept {
    return impl_->external;
}
std::string Session::committed_fit(std::uint32_t slot) {
    impl_->guard();
    const auto d = impl_->machine.committed_model(slot);
    const auto p = impl_->root / "artifacts" / provenance::hex(d);
    const auto bytes = impl_->read_artifact(d, std::filesystem::file_size(p));
    if (!bytes.starts_with("RPFI063\n"))
        bad("run fitted envelope required");
    model(slot, bytes, impl_->machine.state().training, true);
    return bytes;
}
void Session::reserve_execution() {
    impl_->guard(32768 + 239);
}
void Session::complete_execution_verified(const native_execution::Outcome& outcome) {
    const auto v = outcome.view();
    const auto& p = v.proof;
    const auto& s = impl_->machine.state();
    if (s.pending != 1 || p.id != s.pending_case || p.external != impl_->external ||
        p.source != parse(source_hash) || p.build != parse(build_contract_hash) ||
        p.dataset != s.training || p.models != s.models || p.quote_hash != source_commitment())
        bad("run execution provenance");
    const auto c = native_design::candidates()[p.id.candidate - 1];
    if (c.policy == native_design::Policy::learned) {
        const auto envelope = committed_fit(c.model_slot);
        const auto f = native_training::decode_fit(envelope);
        if (provenance::sha256(envelope) != p.fit || f.proof.model != p.model || f.model != v.model)
            bad("run execution model mismatch");
    }
    Event e{};
    e.kind = Kind::complete;
    e.id = p.id;
    e.artifact = provenance::sha256(outcome.bytes());
    e.bytes = outcome.bytes().size();
    impl_->command(e, outcome.bytes(), true);
}
void Session::complete_durable_execution(const native_execution::DurableOutcome& outcome) {
    const auto w = outcome.view();
    const auto& v = w.result;
    const auto& p = v.proof;
    const auto& s = impl_->machine.state();
    if (s.pending != 1 || p.id != s.pending_case || p.external != impl_->external ||
        p.source != parse(source_hash) || p.build != parse(build_contract_hash) ||
        p.dataset != s.training || p.models != s.models || p.quote_hash != source_commitment())
        bad("run execution provenance");
    const auto c = native_design::candidates()[p.id.candidate - 1];
    if (c.policy == native_design::Policy::learned) {
        const auto envelope = committed_fit(c.model_slot);
        const auto f = native_training::decode_fit(envelope);
        if (provenance::sha256(envelope) != p.fit || f.proof.model != p.model || f.model != v.model)
            bad("run execution model mismatch");
    }
    if (impl_->active_wal != native_execution::wal_name(p.id) || impl_->active_wal_case != p.id)
        bad("run active WAL identity");
    native_execution::inspect_wal(actor_wal_path(p.id), w);
    Event e{};
    e.kind = Kind::complete;
    e.id = p.id;
    e.artifact = provenance::sha256(outcome.bytes());
    e.bytes = outcome.bytes().size();
    impl_->command(e, outcome.bytes(), true);
    impl_->retained_wals.insert(impl_->active_wal);
    impl_->retained_wal_bytes += w.wal.bytes;
    impl_->active_wal.clear();
    impl_->active_wal_bound = 0;
}
void Session::complete_archived_execution(const native_execution::ArchivedOutcome& outcome) {
    const auto archived = outcome.view();
    const auto& w = archived.durable;
    const auto& v = w.result;
    const auto& p = v.proof;
    const auto& s = impl_->machine.state();
    if (s.pending != 1 || p.id != s.pending_case || p.external != impl_->external ||
        p.source != parse(source_hash) || p.build != parse(build_contract_hash) ||
        p.dataset != s.training || p.models != s.models || p.quote_hash != source_commitment())
        bad("run execution provenance");
    const auto c = native_design::candidates()[p.id.candidate - 1];
    if (c.policy == native_design::Policy::learned) {
        const auto envelope = committed_fit(c.model_slot);
        const auto f = native_training::decode_fit(envelope);
        if (provenance::sha256(envelope) != p.fit || f.proof.model != p.model || f.model != v.model)
            bad("run execution model mismatch");
    }
    if (impl_->active_wal != native_execution::wal_name(p.id) || impl_->active_wal_case != p.id)
        bad("run active WAL identity");
    if (!impl_->active_archive)
        bad("run archive mode");
    native_execution::inspect_wal(actor_wal_path(p.id), w);
    native_execution::inspect_archive(
        archived_wal_path(p.id), archived,
        [](void* p, std::uint64_t) { static_cast<Session*>(p)->checkpoint(); }, this);
    Event e{};
    e.kind = Kind::complete;
    e.id = p.id;
    e.artifact = provenance::sha256(outcome.bytes());
    e.bytes = outcome.bytes().size();
    impl_->command(e, outcome.bytes(), true);
    impl_->retained_wals.insert(impl_->active_wal + ".z");
    impl_->retained_wals.insert(impl_->active_wal);
    impl_->raw_duplicates.emplace(impl_->active_wal, p.id);
    impl_->retained_wal_bytes += archived.archive.bytes;
    impl_->retained_wal_bytes += w.wal.bytes;
    impl_->active_wal.clear();
    impl_->active_wal_bound = 0;
    impl_->active_archive = false;
}
std::filesystem::path Session::actor_wal_path(Case c) const {
    return impl_->root / "wal" / native_execution::wal_name(c);
}
std::filesystem::path Session::reserve_actor_wal(Case c) {
    if (impl_->machine.state().pending || !impl_->active_wal.empty() ||
        !impl_->active_trace.empty())
        bad("run WAL reservation state");
    const auto name = native_execution::wal_name(c);
    Event preview_event{};
    preview_event.kind = Kind::issue;
    preview_event.id = c;
    preview_event.sequence = impl_->machine.state().sequence + 1;
    auto preview = impl_->machine;
    if (preview.apply(preview_event) != Status::ok)
        bad("run WAL reservation phase");
    if (!std::filesystem::is_directory(impl_->root / "wal") ||
        std::filesystem::is_symlink(impl_->root / "wal") ||
        std::filesystem::exists(actor_wal_path(c)))
        bad("run WAL reservation path");
    impl_->guard(native_execution::wal_max_bytes + native_execution::wal_result_max_bytes + 239);
    impl_->active_wal = name;
    impl_->active_wal_case = c;
    impl_->active_wal_bound = native_execution::wal_max_bytes;
    return actor_wal_path(c);
}
void Session::actor_wal_checkpoint(std::uint64_t additional) {
    if (impl_->active_wal.empty() || impl_->machine.state().pending != 1 ||
        impl_->machine.state().pending_case != impl_->active_wal_case)
        bad("run WAL checkpoint state");
    const auto p = actor_wal_path(impl_->active_wal_case);
    const auto size = std::filesystem::exists(p) ? std::filesystem::file_size(p) : 0;
    if (size > impl_->active_wal_bound || additional > impl_->active_wal_bound - size)
        bad("run WAL append bound");
    impl_->guard(additional + native_execution::wal_result_max_bytes + 239);
}
std::filesystem::path Session::archived_wal_path(Case c) const {
    return impl_->root / "wal" / native_execution::archive_name(c);
}
std::filesystem::path Session::reserve_archived_wal(Case c) {
    (void)reclaim_archived_wals();
    const auto path = reserve_actor_wal(c);
    if (std::filesystem::exists(archived_wal_path(c)))
        bad("run archive already exists");
    impl_->guard(native_execution::wal_max_bytes + native_execution::archive_max_bytes +
                 native_execution::archive_result_max_bytes + 239);
    impl_->active_archive = true;
    return path;
}
void Session::archive_checkpoint(std::uint64_t additional) {
    if (!impl_->active_archive || impl_->machine.state().pending != 1 ||
        impl_->machine.state().pending_case != impl_->active_wal_case)
        bad("run archive checkpoint state");
    const auto p = archived_wal_path(impl_->active_wal_case);
    auto bytes = std::filesystem::exists(p) ? std::filesystem::file_size(p) : 0;
    if (bytes > native_execution::archive_max_bytes ||
        additional > native_execution::archive_max_bytes - bytes)
        bad("run archive capacity");
    impl_->guard(additional + native_execution::archive_result_max_bytes + 239);
}
std::uint64_t Session::reclaim_archived_wals() {
    impl_->guard();
    if (impl_->machine.state().pending || !impl_->active_wal.empty() ||
        !impl_->active_trace.empty())
        bad("run reclaim pending");
    std::uint64_t removed{};
    while (!impl_->raw_duplicates.empty()) {
        const auto entry = *impl_->raw_duplicates.begin();
        const auto payload = committed_execution(entry.second);
        const auto archived = native_execution::decode_archive_result(payload);
        native_execution::inspect_archive(
            archived_wal_path(entry.second), archived,
            [](void* p, std::uint64_t) { static_cast<Session*>(p)->checkpoint(); }, this);
        native_execution::inspect_wal(actor_wal_path(entry.second), archived.durable);
        if (::unlink(actor_wal_path(entry.second).c_str()) != 0)
            io("run reclaim raw unlink");
        directory(impl_->root / "wal");
        impl_->retained_wal_bytes -= archived.durable.wal.bytes;
        impl_->retained_wals.erase(entry.first);
        impl_->raw_duplicates.erase(entry.first);
        removed += archived.durable.wal.bytes;
    }
    return removed;
}
std::string Session::committed_execution(Case c) {
    impl_->guard();
    const auto hash = impl_->machine.committed_artifact(c);
    const auto p = impl_->root / "artifacts" / provenance::hex(hash);
    return impl_->read_artifact(hash, std::filesystem::file_size(p));
}
void Session::complete_metric(Case c, const native_design::CaseMetric& metric) {
    const auto data = encode_metric(c, metric);
    Event e{};
    e.kind = Kind::complete;
    e.id = c;
    e.artifact = provenance::sha256(data);
    e.bytes = data.size();
    impl_->command(e, data, true);
}
native_design::Selection Session::select() {
    const auto s = impl_->machine.selection();
    Event e{};
    e.kind = Kind::select;
    e.candidate = s.candidate;
    e.baseline = s.baseline;
    e.artifact = impl_->machine.selection_digest();
    impl_->command(e);
    return s;
}
void Session::begin_reserved() {
    Event e{};
    e.kind = Kind::reserved;
    impl_->command(e);
}
void Session::finish_reserved() {
    Event e{};
    e.kind = Kind::finish;
    e.artifact = impl_->machine.result_digest();
    impl_->command(e);
}
void Session::checkpoint() {
    impl_->guard();
}
void Session::stop(Digest d) {
    impl_->stop(d);
}
const State& Session::state() const noexcept {
    return impl_->machine.state();
}
std::uint64_t Session::owned_bytes() const {
    return impl_->used();
}
std::filesystem::path Session::trace_export_path(Case c) const {
    return impl_->root / "traces" / native_trace::directory_name(c);
}
std::uint64_t Session::trace_bytes() const noexcept {
    return impl_->retained_trace_bytes;
}
std::filesystem::path Session::begin_trace_export(Case c, native_trace::Diagnostics diagnostics) {
    auto& x = *impl_;
    x.guard();
    if (x.machine.state().pending || !x.active_wal.empty() || !x.active_trace.empty() ||
        x.traces.contains(native_trace::directory_name(c)))
        bad("trace067 export phase/already present");
    const auto payload = committed_execution(c);
    const auto a = native_execution::decode_archive_result(payload);
    if (a.durable.result.proof.id != c)
        bad("trace067 source identity");
    native_execution::inspect_archive(archived_wal_path(c), a);
    if (!std::filesystem::is_directory(x.root / "traces") ||
        std::filesystem::is_symlink(x.root / "traces"))
        bad("trace067 missing owned root");
    if (x.retained_trace_bytes > native_trace::retained_max_bytes - native_trace::export_max_bytes)
        bad("trace067 retained quota");
    x.guard(native_trace::export_max_bytes);
    const auto name = native_trace::directory_name(c, true);
    const auto path = x.root / "traces" / name;
    if (std::filesystem::exists(trace_export_path(c)) || ::mkdir(path.c_str(), 0700) != 0)
        bad("trace067 existing export path");
    x.active_trace = name;
    x.active_trace_case = c;
    if (::chmod(path.c_str(), 0700) != 0)
        io("trace067 staging chmod");
    directory(x.root / "traces");
    diagnostics.notify(native_trace::TracePhase::staging_created);
    return path;
}
void Session::trace_checkpoint(std::uint64_t n) {
    auto& x = *impl_;
    if (x.active_trace.empty())
        bad("trace067 no active export");
    const auto used = x.staging_bytes();
    if (used > native_trace::export_max_bytes || n > native_trace::export_max_bytes - used)
        bad("trace067 export quota");
    if (x.retained_trace_bytes > native_trace::retained_max_bytes - used ||
        n > native_trace::retained_max_bytes - x.retained_trace_bytes - used)
        bad("trace067 retained quota");
    x.guard(n);
}
native_trace::Receipt Session::inspect_trace(Case c) {
    auto& x = *impl_;
    x.guard();
    const auto it = x.traces.find(native_trace::directory_name(c));
    if (it == x.traces.end())
        bad("trace067 not retained");
    const auto t = it->second;
    x.trace_binding(t);
    native_trace::inspect_export(trace_export_path(c), t);
    const auto path = trace_export_path(c) / "receipt.bin";
    int f = ::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (f < 0)
        io("trace067 receipt open");
    std::string b;
    try {
        b = read_at(f, native_trace::receipt_bytes, 0);
        ::close(f);
    } catch (...) {
        ::close(f);
        throw;
    }
    if (b != native_trace::encode_receipt(t))
        bad("trace067 receipt changed");
    return t;
}
void Session::publish_trace(const native_trace::SealedTrace& sealed,
                            native_trace::Diagnostics diagnostics) {
    auto& x = *impl_;
    const auto t = sealed.view();
    if (x.active_trace.empty() || x.active_trace_case != t.id)
        bad("trace067 publish identity");
    x.trace_binding(t);
    trace_checkpoint(native_trace::receipt_bytes);
    const auto path = x.root / "traces" / x.active_trace;
    const auto receipt = path / "receipt.bin";
    int f = ::open(receipt.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (f < 0)
        io("trace067 receipt create");
    try {
        write_at(f, sealed.bytes(), 0);
        sync(f);
        ::close(f);
    } catch (...) {
        ::close(f);
        throw;
    }
    diagnostics.notify(native_trace::TracePhase::receipt_synced);
    native_trace::inspect_export(path, t);
    if (x.staging_bytes() != native_trace::physical_bytes(t))
        bad("trace067 byte accounting");
    directory(path);
    const auto final = trace_export_path(t.id);
    if (std::filesystem::exists(final))
        bad("trace067 publication exists");
    // Reserve cache node before irreversible publication; all files are synced first.
    const auto name = native_trace::directory_name(t.id);
    if (!x.traces.emplace(name, t).second)
        bad("trace067 duplicate publication");
    if (::rename(path.c_str(), final.c_str()) != 0) {
        x.traces.erase(name);
        io("trace067 publication rename");
    }
    x.retained_trace_bytes += native_trace::physical_bytes(t);
    x.active_trace.clear();
    diagnostics.notify(native_trace::TracePhase::export_renamed);
    try {
        directory(x.root / "traces");
        diagnostics.notify(native_trace::TracePhase::export_parent_synced);
    } catch (...) {
        x.poisoned = true;
        throw;
    }
}
void Session::abort_trace_export(native_trace::Diagnostics diagnostics) {
    auto& x = *impl_;
    if (x.active_trace.empty())
        return;
    (void)x.staging_bytes();
    const auto path = x.root / "traces" / x.active_trace;
    std::uint32_t removed{};
    for (auto name :
         {"timeline.csv.gz", "points.csv.gz", "coverage.bin.gz", "receipt.bin", ".DS_Store"}) {
        const auto p = path / name;
        if (!std::filesystem::exists(p))
            continue;
        if (::unlink(p.c_str()) != 0)
            io("trace068 abort unlink");
        directory(path);
        diagnostics.notify(native_trace::TracePhase::erase_unlinked, ++removed);
    }
    if (::rmdir(path.c_str()) != 0)
        io("trace067 abort directory");
    directory(x.root / "traces");
    x.active_trace.clear();
}
std::uint64_t Session::erase_trace_export(Case c, native_trace::Diagnostics diagnostics) {
    auto& x = *impl_;
    if (!x.active_trace.empty() || !x.active_wal.empty() || x.machine.state().pending)
        bad("trace067 erase phase");
    const auto t = inspect_trace(c);
    const auto payload = committed_execution(c);
    native_execution::inspect_archive(archived_wal_path(c),
                                      native_execution::decode_archive_result(payload));
    const auto name = native_trace::directory_name(c, true);
    const auto path = x.root / "traces" / name;
    if (std::filesystem::exists(path))
        bad("trace067 erase pending exists");
    if (::rename(trace_export_path(c).c_str(), path.c_str()) != 0)
        io("trace067 erase rename");
    x.active_trace = name;
    x.active_trace_case = c;
    x.retained_trace_bytes -= native_trace::physical_bytes(t);
    x.traces.erase(native_trace::directory_name(c));
    diagnostics.notify(native_trace::TracePhase::erase_renamed);
    try {
        directory(x.root / "traces");
        abort_trace_export(diagnostics);
    } catch (...) {
        x.poisoned = true;
        throw;
    }
    return native_trace::physical_bytes(t);
}
} // namespace research::native_run
