#include "conformance_059_inventory.hpp"
#include "research/build.hpp"
#include "research/native_design.hpp"
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <fcntl.h>
#include <set>
#include <sys/random.h>
#include <sys/stat.h>
#include <unistd.h>
namespace research::native_design {
namespace {
[[noreturn]] void io(const char* m) {
    throw JournalError(JournalFailure::io, std::string(m) + ": " + std::strerror(errno));
}
[[noreturn]] void bad(const char* m) {
    throw JournalError(JournalFailure::corrupt, m);
}
bool nonzero(Digest d) noexcept {
    return std::any_of(d.begin(), d.end(), [](auto x) { return x != 0; });
}
Digest unhex(std::string_view text) {
    if (text.size() != 64)
        bad("design digest length");
    Digest d{};
    auto digit = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
    };
    for (std::size_t i = 0; i < 32; ++i) {
        const auto a = digit(text[2 * i]), b = digit(text[2 * i + 1]);
        if (a < 0 || b < 0)
            bad("design digest syntax");
        d[i] = static_cast<std::uint8_t>(16 * a + b);
    }
    return d;
}
void sync(int fd) {
    while (::fsync(fd) != 0)
        if (errno != EINTR)
            io("design fsync");
}
void directory(const std::filesystem::path& p) {
    int fd = ::open(p.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        io("design directory");
    try {
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
}
void regular(const std::filesystem::path& p) {
    if (std::filesystem::is_symlink(p) || !std::filesystem::is_regular_file(p))
        bad("design regular file required");
}
std::string read(const std::filesystem::path& p, std::uint64_t max = 1048576) {
    regular(p);
    auto size = std::filesystem::file_size(p);
    if (size > max)
        bad("design file capacity");
    std::string b(static_cast<std::size_t>(size), '\0');
    int fd = ::open(p.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
        io("design read open");
    std::size_t done{};
    try {
        while (done < b.size()) {
            auto n = ::read(fd, b.data() + done, b.size() - done);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                io("design read");
            }
            if (n == 0)
                bad("design short file");
            done += static_cast<std::size_t>(n);
        }
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
    return b;
}
void write_new(const std::filesystem::path& p, std::string_view b) {
    int fd = ::open(p.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0)
        io("design exclusive file");
    std::size_t done{};
    try {
        while (done < b.size()) {
            auto n = ::write(fd, b.data() + done, b.size() - done);
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                io("design write");
            }
            if (n == 0)
                io("design zero write");
            done += static_cast<std::size_t>(n);
        }
        sync(fd);
    } catch (...) {
        ::close(fd);
        throw;
    }
    if (::close(fd) != 0)
        io("design close");
}
void relative(std::string_view text) {
    if (text.empty() || text.size() > 512 ||
        text.find_first_of("\\\r\t") != std::string_view::npos ||
        text.find('\0') != std::string_view::npos)
        bad("design relative path");
    std::filesystem::path p(text);
    if (p.is_absolute() || p.lexically_normal().generic_string() != text)
        bad("design normalized relative path");
    for (const auto& part : p)
        if (part == "." || part == ".." || part.empty())
            bad("design traversal");
}
void ancestry(const std::filesystem::path& root, const std::filesystem::path& p) {
    auto current = root;
    for (const auto& part : p) {
        current /= part;
        if (std::filesystem::is_symlink(current))
            bad("design symlink component");
    }
}
std::string bytes(Digest d) {
    return {reinterpret_cast<const char*>(d.data()), d.size()};
}
std::string encode(const Frozen& d) {
    if (d.role > Role::reserved_synthetic || !nonzero(d.campaign) || !nonzero(d.root_commit) ||
        !nonzero(d.creator) || !nonzero(d.creator_build) || !nonzero(d.evidence) ||
        !nonzero(d.artifacts) || !d.verified_files || d.verified_files > 4096 ||
        d.verified_bytes > 17179869184ULL)
        bad("design fields");
    if (d.role == Role::reserved_synthetic &&
        (!d.reference059 || d.evidence != unhex(detail::inventory059_sha) ||
         d.verified_files != 1744))
        bad("design reserved conformance binding");
    return "RPNATIVEFREEZE060\nrole " + std::to_string(static_cast<unsigned>(d.role)) +
           "\ncampaign " + provenance::hex(d.campaign) + "\nroot_commit " +
           provenance::hex(d.root_commit) + "\ncreator " + provenance::hex(d.creator) +
           "\ncreator_build " + provenance::hex(d.creator_build) + "\nevidence " +
           provenance::hex(d.evidence) + "\nreference059 " + std::to_string(d.reference059) +
           "\nverified_files " + std::to_string(d.verified_files) + "\nverified_bytes " +
           std::to_string(d.verified_bytes) + "\nartifacts " + provenance::hex(d.artifacts) + "\n";
}
Frozen decode(std::string_view text) {
    if (text.size() > 2048 || !text.starts_with("RPNATIVEFREEZE060\n"))
        bad("design signature");
    Frozen d{};
    std::size_t at = 18;
    const auto value = [&](std::string_view name) {
        const auto end = text.find('\n', at);
        if (end == std::string_view::npos || !text.substr(at).starts_with(std::string(name) + " "))
            bad("design field order");
        auto v = text.substr(at + name.size() + 1, end - at - name.size() - 1);
        at = end + 1;
        return v;
    };
    const auto number = [&](std::string_view name) {
        auto v = value(name);
        std::uint64_t n{};
        auto parsed = std::from_chars(v.data(), v.data() + v.size(), n);
        if (parsed.ec != std::errc{} || parsed.ptr != v.data() + v.size())
            bad("design scalar");
        return n;
    };
    const auto role = number("role");
    if (role > 1)
        bad("design role");
    d.role = static_cast<Role>(role);
    d.campaign = unhex(value("campaign"));
    d.root_commit = unhex(value("root_commit"));
    d.creator = unhex(value("creator"));
    d.creator_build = unhex(value("creator_build"));
    d.evidence = unhex(value("evidence"));
    const auto ref = number("reference059");
    if (ref > 1)
        bad("design reference flag");
    d.reference059 = ref != 0;
    const auto files = number("verified_files");
    if (files > 4096)
        bad("design file count");
    d.verified_files = static_cast<std::uint32_t>(files);
    d.verified_bytes = number("verified_bytes");
    d.artifacts = unhex(value("artifacts"));
    if (at != text.size() || encode(d) != text)
        bad("design canonical encoding");
    d.external = provenance::sha256(text);
    return d;
}
Frozen freeze(const std::filesystem::path& dir, std::string_view inventory,
              const VerifiedInventory& proof, Role role) {
    if (provenance::hex(provenance::sha256(inventory)) != source_hash)
        throw JournalError(JournalFailure::incompatible, "design creator inventory");
    if (role == Role::reserved_synthetic && (!proof.reference059() || proof.files() != 1744 ||
                                             proof.digest() != unhex(detail::inventory059_sha)))
        throw JournalError(JournalFailure::incompatible, "design requires verified059 evidence");
    auto parent = dir.parent_path();
    if (parent.empty())
        parent = ".";
    if (role == Role::reserved_synthetic &&
        std::filesystem::space(parent).available < 3221225472ULL)
        throw JournalError(JournalFailure::io, "design requires3GiB free");
    if (!std::filesystem::create_directory(dir))
        throw JournalError(JournalFailure::io, "new design directory required");
    if (::chmod(dir.c_str(), 0700) != 0)
        io("design directory mode");
    Digest root{};
    if (role == Role::public_fixture)
        root = provenance::sha256("RPNATIVE060_PUBLIC_FIXTURE_NOT_RESERVED");
    else if (::getentropy(root.data(), root.size()) != 0)
        io("design entropy");
    auto all = components();
    all.push_back({"source-manifest.sha256", std::string(inventory)});
    all.push_back({"creator-build.sha256", std::string(build_contract_hash) + "\n"});
    all.push_back({"conformance.sha256", provenance::hex(proof.digest()) + "\n"});
    std::sort(all.begin(), all.end(), [](const auto& a, const auto& b) { return a.name < b.name; });
    std::string manifest;
    for (const auto& a : all) {
        relative(a.name);
        manifest += provenance::hex(provenance::sha256(a.bytes)) + "  " + a.name + "\n";
        write_new(dir / a.name, a.bytes);
    }
    Frozen d{};
    d.role = role;
    d.campaign = provenance::sha256("RPNATIVEID060\n" + bytes(root));
    d.root_commit = provenance::sha256(bytes(root));
    d.creator = unhex(source_hash);
    d.creator_build = unhex(build_contract_hash);
    d.evidence = proof.digest();
    d.verified_files = proof.files();
    d.verified_bytes = proof.bytes();
    d.reference059 = proof.reference059();
    d.artifacts = provenance::sha256(manifest);
    const auto text = encode(d);
    d.external = provenance::sha256(text);
    write_new(dir / "artifact-manifest.sha256", manifest);
    write_new(dir / "seed.root", bytes(root));
    write_new(dir / "design.txt", text);
    write_new(dir / "frozen.ok", provenance::hex(d.external) + "\n");
    directory(dir);
    directory(parent);
    return d;
}
} // namespace
Digest file_hash(const std::filesystem::path& path) {
    regular(path);
    int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
    if (fd < 0)
        io("design hash open");
    provenance::Sha256 h;
    std::array<std::uint8_t, 65536> buffer{};
    try {
        for (;;) {
            const auto n = ::read(fd, buffer.data(), buffer.size());
            if (n < 0) {
                if (errno == EINTR)
                    continue;
                io("design hash read");
            }
            if (!n)
                break;
            if (h.update(std::span(buffer).first(static_cast<std::size_t>(n))) != Status::ok)
                bad("design hash capacity");
        }
    } catch (...) {
        ::close(fd);
        throw;
    }
    ::close(fd);
    return h.finish();
}
VerifiedInventory verify_inventory(const std::filesystem::path& root, std::string_view inventory,
                                   Digest expected) {
    if (inventory.size() > 1048576 || provenance::sha256(inventory) != expected ||
        inventory.empty() || std::filesystem::is_symlink(root) ||
        !std::filesystem::is_directory(root))
        bad("design proof inventory");
    std::size_t at{};
    std::string previous;
    std::uint32_t files{};
    std::uint64_t size{};
    while (at < inventory.size()) {
        const auto end = inventory.find('\n', at);
        if (end == std::string_view::npos || end - at < 67)
            bad("design inventory line");
        const auto line = inventory.substr(at, end - at);
        if (line.substr(64, 2) != "  ")
            bad("design inventory separator");
        const auto hash = unhex(line.substr(0, 64));
        const auto name = std::string(line.substr(66));
        relative(name);
        if (!previous.empty() && name <= previous)
            bad("design inventory sorting/duplicate");
        ancestry(root, name);
        const auto path = root / name;
        regular(path);
        const auto n = std::filesystem::file_size(path);
        if (n > 1073741824ULL || files == 4096 || size > 17179869184ULL - n)
            bad("design verification budget");
        if (file_hash(path) != hash)
            bad("design proof file hash");
        size += n;
        ++files;
        previous = name;
        at = end + 1;
    }
    std::uint32_t actual{};
    for (const auto& e : std::filesystem::recursive_directory_iterator(root)) {
        if (e.is_symlink())
            bad("design proof symlink");
        if (e.is_regular_file() && e.path().filename() != ".DS_Store")
            ++actual;
        else if (!e.is_regular_file() && !e.is_directory())
            bad("design special file");
    }
    if (actual != files)
        bad("design extra/missing proof files");
    return VerifiedInventory(expected, files, size);
}
std::string_view reference_inventory() noexcept {
    static const std::string inventory = [] {
        std::string value;
        for (const auto chunk : detail::inventory059_chunks)
            value.append(chunk);
        return value;
    }();
    return inventory;
}
VerifiedInventory verify_reference059(const std::filesystem::path& root) {
    auto v = verify_inventory(root, reference_inventory(), unhex(detail::inventory059_sha));
    v.reference059_ = true;
    return v;
}
Frozen freeze_fixture(const std::filesystem::path& dir, std::string_view inventory,
                      const VerifiedInventory& proof) {
    return freeze(dir, inventory, proof, Role::public_fixture);
}
Frozen freeze_reserved(const std::filesystem::path& dir, std::string_view inventory,
                       const VerifiedInventory& proof) {
    return freeze(dir, inventory, proof, Role::reserved_synthetic);
}
Frozen load(const std::filesystem::path& dir, Digest expected) {
    if (std::filesystem::is_symlink(dir) || !std::filesystem::is_directory(dir))
        bad("design directory type");
    const auto text = read(dir / "design.txt", 2048);
    auto d = decode(text);
    if (d.external != expected || read(dir / "frozen.ok", 65) != provenance::hex(expected) + "\n")
        bad("design external commitment");
    const auto manifest = read(dir / "artifact-manifest.sha256");
    if (provenance::sha256(manifest) != d.artifacts)
        bad("design artifact manifest");
    auto expected_parts = components();
    expected_parts.push_back({"source-manifest.sha256", read(dir / "source-manifest.sha256")});
    expected_parts.push_back({"creator-build.sha256", provenance::hex(d.creator_build) + "\n"});
    expected_parts.push_back({"conformance.sha256", provenance::hex(d.evidence) + "\n"});
    std::sort(expected_parts.begin(), expected_parts.end(),
              [](const auto& a, const auto& b) { return a.name < b.name; });
    std::string canonical;
    std::set<std::string> names{"design.txt", "frozen.ok", "seed.root", "artifact-manifest.sha256"};
    for (const auto& a : expected_parts) {
        if (read(dir / a.name) != a.bytes)
            bad("design scientific artifact mismatch");
        canonical += provenance::hex(provenance::sha256(a.bytes)) + "  " + a.name + "\n";
        names.insert(a.name);
    }
    if (canonical != manifest || file_hash(dir / "source-manifest.sha256") != d.creator)
        bad("design source binding");
    const auto seed = read(dir / "seed.root", 32);
    if (seed.size() != 32 || provenance::sha256(seed) != d.root_commit ||
        provenance::sha256("RPNATIVEID060\n" + seed) != d.campaign)
        bad("design seed commitment");
    if (d.role == Role::public_fixture &&
        seed != bytes(provenance::sha256("RPNATIVE060_PUBLIC_FIXTURE_NOT_RESERVED")))
        bad("design fixture root");
    struct stat st{};
    if (::stat((dir / "seed.root").c_str(), &st) != 0 || (st.st_mode & 077) != 0)
        bad("design private root permissions");
    std::set<std::string> actual;
    for (const auto& e : std::filesystem::directory_iterator(dir)) {
        if (e.is_symlink() || !e.is_regular_file())
            bad("design artifact type");
        if (e.path().filename() != ".DS_Store")
            actual.insert(e.path().filename().string());
    }
    if (actual != names)
        bad("design unexpected artifact");
    return d;
}
} // namespace research::native_design
