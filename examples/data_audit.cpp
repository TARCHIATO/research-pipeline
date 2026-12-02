#include "../scenarios/data_fixture.hpp"
#include "research/build.hpp"
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>

int main(int argc, char** argv) {
    using namespace research;
    using namespace research::data;
    try {
        if (argc != 2)
            throw std::runtime_error("Usage: data_audit NEW_OUTPUT_DIRECTORY");
        const std::filesystem::path dir(argv[1]);
        if (!std::filesystem::create_directory(dir))
            throw std::runtime_error("output must be new");
        qualification::Fixture f;
        f.build();
        const auto n = fit_normalizer(f.rows, f.split);
        if (!n)
            throw std::runtime_error("training-only normalizer");
        std::ofstream quotes(dir / "quotes.csv"), rows(dir / "labels.csv");
        quotes.exceptions(std::ios::badbit | std::ios::failbit);
        rows.exceptions(std::ios::badbit | std::ios::failbit);
        quotes << "index,sequence,available,exchange,bid,ask,bid_size,ask_size,snapshot,session,"
                  "generation,instrument,computed,valid_until,spread_ticks,ofi_event,ofi_since_"
                  "snapshot,imbalance\n";
        quotes << std::setprecision(17);
        for (std::size_t i = 0; i < f.quotes.size(); ++i) {
            const auto& q = f.quotes[i];
            const auto& s = f.requests[i].features;
            quotes << i << ',' << q.stamp.sequence << ',' << q.stamp.available.value << ','
                   << q.stamp.exchange.value << ',' << q.bid.value << ',' << q.ask.value << ','
                   << q.bid_size.value << ',' << q.ask_size.value << ',' << q.stamp.full_snapshot
                   << ',' << q.stamp.identity.session << ',' << q.stamp.identity.generation << ','
                   << q.stamp.identity.instrument << ',' << s.computed.value << ','
                   << s.valid_until.value << ',' << s.spread_ticks.value << ',' << s.ofi_event.value
                   << ',' << s.ofi_since_snapshot.value << ',' << s.imbalance << '\n';
        }
        rows << "id,source_index,decision,status,basis,entry,exit,entry_due,exit_due,mature_at,mid_"
                "change_twice,long_net,short_net,fold,exclusion,x0,x1,x2,x3,z0,z1,z2,z3\n";
        rows << std::setprecision(17);
        std::array<std::size_t, 4> folds{};
        std::array<std::size_t, 8> statuses{};
        for (const auto& row : f.rows) {
            const auto m = membership(row, f.split);
            const auto x = feature_vector(row.request.features);
            const auto z = normalize(row.request.features, n.value);
            if (!x || !z)
                throw std::runtime_error("feature transform");
            ++folds[static_cast<std::size_t>(m.fold)];
            ++statuses[static_cast<std::size_t>(row.status)];
            const auto index = [](std::size_t i) {
                return i == no_quote ? -1 : static_cast<std::int64_t>(i);
            };
            rows << row.request.id << ',' << row.request.source_index << ','
                 << row.request.decision.value << ',' << static_cast<unsigned>(row.status) << ','
                 << index(row.basis_index) << ',' << index(row.entry_index) << ','
                 << index(row.exit_index) << ',' << row.entry_due.value << ',' << row.exit_due.value
                 << ',' << row.mature_at.value << ',' << row.mid_change_twice << ','
                 << row.long_net.value << ',' << row.short_net.value << ','
                 << static_cast<unsigned>(m.fold) << ',' << static_cast<unsigned>(m.reason);
            for (const auto v : x.value)
                rows << ',' << v;
            for (const auto v : z.value)
                rows << ',' << v;
            rows << '\n';
        }
        std::ostringstream report;
        report
            << std::setprecision(17) << "{\n  \"source_hash\":\"" << source_hash
            << "\",\n  \"feature_schema\":1,\n  \"label_schema\":1,\n  \"synthetic_only\":true,\n"
            << "  \"quotes\":" << f.quotes.size() << ",\n  \"cutoff\":" << f.cutoff.value
            << ",\n  \"tick\":" << f.features.tick.value
            << ",\n  \"latency\":" << f.labels.latency.value
            << ",\n  \"horizon\":" << f.labels.horizon.value
            << ",\n  \"max_wait\":" << f.labels.max_wait.value
            << ",\n  \"max_quote_gap\":" << f.labels.max_quote_gap.value
            << ",\n  \"fee_per_side\":" << f.labels.fee_per_side.value
            << ",\n  \"validation_begin\":" << f.split.validation_begin.value
            << ",\n  \"test_begin\":" << f.split.test_begin.value
            << ",\n  \"test_end\":" << f.split.test_end.value
            << ",\n  \"embargo\":" << f.split.embargo.value
            << ",\n  \"training_count\":" << n.value.count
            << ",\n  \"training_until\":" << n.value.training_until.value
            << ",\n  \"fold_counts\":[" << folds[0] << ',' << folds[1] << ',' << folds[2] << ','
            << folds[3] << "],\n  \"label_status_counts\":[";
        for (std::size_t j = 0; j < statuses.size(); ++j)
            report << (j ? "," : "") << statuses[j];
        report << "],\n  \"normalizer_mean\":[";
        for (std::size_t j = 0; j < feature_count; ++j)
            report << (j ? "," : "") << n.value.mean[j];
        report << "],\n  \"normalizer_scale\":[";
        for (std::size_t j = 0; j < feature_count; ++j)
            report << (j ? "," : "") << n.value.scale[j];
        report << "]\n}\n";
        std::ofstream out(dir / "report.json");
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out << report.str();
        std::cout << report.str();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
