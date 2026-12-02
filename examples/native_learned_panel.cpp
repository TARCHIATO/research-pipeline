#include "../scenarios/family_output.hpp"
#include "research/build.hpp"
#include "research/decision_explanation.hpp"
#include "research/native_calibration.hpp"
#include "research/native_design.hpp"
#include "research/native_fit.hpp"
#include "research/native_run.hpp"
#include <algorithm>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
using namespace research;
namespace nc = native_calibration;
namespace nf = native_family;
namespace ns = native_scenario;
constexpr std::string_view receipt_sha =
    "9b5ac7d7b8505b4ab636805d04601b72b362dcd602905b29b4d0fb812230266b";
constexpr std::string_view envelope_sha =
    "2b1731f5f919d59ec26caba8630ce0131c5f51cf98bed2034b2b7f2d62f395f9";
constexpr std::string_view model_sha =
    "a4b97944d4951ed70b7fd0985ed2257bba7f69b76c4404afe9d5d07fb399174b";
constexpr Time epoch{3000000000000ULL};
std::string read(const std::filesystem::path& p, std::uint64_t cap = 2097152) {
    if (std::filesystem::file_size(p) > cap)
        throw std::runtime_error("panel input bound");
    std::ifstream f(p, std::ios::binary);
    if (!f)
        throw std::runtime_error("panel input missing");
    return {std::istreambuf_iterator<char>(f), {}};
}
std::string hex(std::string_view b) {
    return provenance::hex(provenance::sha256(b));
}
std::string load_model(const std::filesystem::path& inputs) {
    const auto receipt = read(inputs / "delivery_integrity.json");
    if (hex(receipt) != receipt_sha)
        throw std::runtime_error("panel068 receipt binding");
    const auto envelope =
        read(inputs / "public-release/session/artifacts" / std::string(envelope_sha), 16384);
    if (hex(envelope) != envelope_sha ||
        receipt.find("\"public-release/session/artifacts/" + std::string(envelope_sha) + "\": \"" +
                     std::string(envelope_sha) + "\"") == std::string::npos)
        throw std::runtime_error("panel fit membership");
    const auto fit = native_training::decode_fit(envelope);
    const auto decoded = learning::decode_model(fit.model);
    if (!decoded || fit.proof.slot != 0 || fit.proof.samples != 106800 ||
        fit.proof.training_until != 1176635000205ULL ||
        provenance::hex(fit.proof.dataset) !=
            "1d24ebe301ed486c8a298b463db46b60cbb5b65153bbf26876961c57d72d4e3b" ||
        hex(fit.model) != model_sha || decoded.value.config.version != 1 ||
        decoded.value.config.available.value >= epoch.value)
        throw std::runtime_error("panel actual train-only fit");
    return std::string(fit.model);
}
nf::Config config(unsigned family, unsigned variant, std::string_view model) {
    if (family > 2 || variant > 2)
        throw std::invalid_argument("panel fixed registry");
    nf::Config cfg{};
    cfg.source = {static_cast<ns::Family>(family), 1, epoch};
    cfg.variant = variant == 0   ? nf::Variant::cash
                  : variant == 1 ? nf::Variant::tracking4
                                 : nf::Variant::learned4;
    if (variant == 2) {
        cfg.model.enabled = true;
        cfg.model.model_size = static_cast<std::uint16_t>(model.size());
        std::copy(model.begin(), model.end(), cfg.model.model.begin());
    }
    return cfg;
}
std::string name(unsigned family, unsigned variant) {
    return "family-" + std::to_string(family) + "-policy-" + std::to_string(variant);
}
void resource(const std::filesystem::path& p) {
    if (native_run::peak_rss() > 536870912 || std::filesystem::space(p).available < 3221225472ULL)
        throw std::runtime_error("panel resource guard");
}
std::string design(std::string_view model) {
    std::string b = "RPNATIVEDECISIONPANEL070\npublic_diagnostic_only "
                    "no_private_campaign_no_selection_no_parameter_tuning\nsource " +
                    std::string(source_hash) + "\nbuild " + build_contract_hash +
                    "\nbaseline_receipt " + std::string(receipt_sha) + "\nmodel " + hex(model) +
                    "\ntraining106800_rows_actual063_fit_imported_from068 no_refit\n";
    b += "three_families_null_persistent_weak_public_ordinal1_epoch3000000000000 "
         "predeclared_four_cells_all_three_learned_plus_persistent_tracking4 "
         "same_financing_costs_risk_limits_closeout\ncalibration_observable_quotes_only100ms_"
         "latency1s_horizon8900_mature1100_unmature overlapping_labels_no_iid_inference\n";
    b += std::string(nc::contract) + std::string(decision_explanation::contract);
    for (unsigned f = 0; f < 3; ++f)
        for (unsigned v = 0; v < 3; ++v)
            b += name(f, v) + " " + hex(nf::binding(config(f, v, model))) + "\n";
    return b;
}
struct Observer {
    nf::Driver* owner{};
    bool learned{};
    nc::Collector calibration{epoch};
    std::ofstream stream, decisions;
    std::uint64_t diagnosed{}, holds{}, cost_blocks{}, risk_blocks{}, ambiguity_blocks{},
        unavailable{};
    bool failed{};
    provenance::Digest model{};
    std::uint64_t version{1};
    static void step(void* p, const ns::Quote& q, const nf::TruthPoint&) noexcept {
        auto& s = *static_cast<Observer*>(p);
        nc::Prediction prediction{};
        const nc::Prediction* ptr = nullptr;
        try {
            const auto* state = s.learned ? s.owner->actor().forecast_state() : nullptr;
            const auto* observed = s.owner->actor().engine().observation();
            if (q.segment == ns::Segment::score && state && observed) {
                const auto& f = state->publication;
                const auto sequence = s.owner->actor().engine().observation_event_sequence();
                const bool eligible =
                    native_design::forecast_coverage(
                        f, observed->stamp.identity, s.model, s.version, sequence, q.available,
                        {q.available.value + ns::cadence}) == ns::cadence;
                if (eligible) {
                    prediction = {f.mean, f.residual_second_moment, f.q10, f.q50, f.q90};
                    ptr = &prediction;
                }
                const auto x = data::feature_vector(state->features);
                s.stream << q.tick << ',' << q.available.value << ',' << q.bid << ',' << q.ask
                         << ',' << q.bid_size << ',' << q.ask_size << ',' << eligible << ','
                         << static_cast<unsigned>(f.reason) << ','
                         << static_cast<unsigned>(f.origin) << ',' << f.mean << ','
                         << f.residual_second_moment << ',' << f.q10 << ',' << f.q50 << ',' << f.q90
                         << ',' << f.support << ',' << f.available.value << ','
                         << f.valid_until.value << ',' << state->features.computed.value << ','
                         << sequence << ',' << f.based_on_event << ',' << static_cast<bool>(x);
                for (unsigned i = 0; i < 4; ++i)
                    s.stream << ',' << (x ? x.value[i] : 0);
                s.stream << '\n';
                s.failed = s.failed || !s.stream.good();
            }
            if (q.segment == ns::Segment::score) {
                const auto* snap = s.owner->actor().intent_snapshot();
                if (!snap || snap->tick != q.tick ||
                    snap->at.value >= s.owner->actor().engine().now().value) {
                    s.failed = true;
                    return;
                }
                const auto gamma = s.owner->actor().source_config().account.target.risk_aversion;
                const auto e = decision_explanation::explain(*snap, gamma);
                if (e.status == Status::ok) {
                    if (!e.consistent) {
                        s.failed = true;
                        return;
                    }
                    ++s.diagnosed;
                    s.holds += e.economic_hold;
                    s.cost_blocks += e.costs_block;
                    s.risk_blocks += e.risk_blocks;
                    s.ambiguity_blocks += e.ambiguity_blocks;
                } else if (e.status == Status::unavailable)
                    ++s.unavailable;
                else {
                    s.failed = true;
                    return;
                }
                const auto& p0 = snap->policy;
                const auto& f0 = snap->forecast;
                const auto& costs = snap->cost.costs;
                auto& o = s.decisions;
                o << q.tick << ',' << snap->at.value << ',' << s.owner->actor().engine().now().value
                  << ',' << snap->forecast_known << ',' << static_cast<unsigned>(e.status) << ','
                  << p0.decision_id << ',' << p0.created.value << ','
                  << static_cast<unsigned>(snap->forecast_status) << ','
                  << static_cast<unsigned>(snap->risk_status) << ','
                  << static_cast<unsigned>(snap->native_status) << ',' << snap->risk_version << ','
                  << s.owner->actor().engine().last_outcome().risk_version << ','
                  << snap->cost.policy.current.value << ',' << snap->account.position.value << ','
                  << p0.candidate.value << ',' << p0.target.value << ',' << p0.lower.value << ','
                  << p0.upper.value << ',' << p0.step.value << ','
                  << static_cast<unsigned>(snap->cost.policy.reason) << ','
                  << static_cast<unsigned>(p0.reason) << ',' << f0.mean_change << ','
                  << f0.ambiguity << ',' << f0.variance << ',' << gamma << ',' << costs.buy_entry
                  << ',' << costs.sell_entry << ',' << costs.readjustment << ',' << costs.long_exit
                  << ',' << costs.short_exit << ',' << costs.short_borrow << ','
                  << snap->cost.adjusted_ambiguity << ',' << snap->permission.may_increase << ','
                  << snap->permission.may_reduce << ',' << snap->native_remaining.value << ','
                  << snap->suggested.value << ',' << snap->venue_pending << ',' << snap->submitted
                  << ',' << p0.objective << ',' << e.consistent << ',' << e.best.value << ','
                  << e.hold << ',' << e.best_objective << ',' << e.without_costs_gain << ','
                  << e.without_risk_gain << ',' << e.without_ambiguity_gain << ',' << e.costs_block
                  << ',' << e.risk_blocks << ',' << e.ambiguity_blocks << ',' << e.economic_hold
                  << ',' << e.execution_blocked << ',' << e.flat_thresholds << ','
                  << e.long_threshold << ',' << e.short_threshold << ',' << e.plus_one << ','
                  << e.minus_one << ',' << e.already_reached << ',' << e.waiting_pending << '\n';
                s.failed = s.failed || !o.good();
            }
            if (s.calibration.observe(q, ptr) != Status::ok)
                s.failed = true;
        } catch (...) {
            s.failed = true;
        }
    }
};
int main(int argc, char** argv) {
    try {
        if (argc != 6)
            return 2;
        const std::string command = argv[1];
        const std::filesystem::path out = argv[2], inputs = argv[3];
        const auto family = static_cast<unsigned>(std::stoul(argv[4])),
                   variant = static_cast<unsigned>(std::stoul(argv[5]));
        const auto model = load_model(inputs);
        const auto frozen = design(model);
        if (command == "prepare") {
            if (std::filesystem::exists(out))
                throw std::runtime_error("panel new output required");
            resource(out.parent_path());
            std::filesystem::create_directories(out);
            std::ofstream(out / "model.model") << model;
            std::ofstream(out / "design.txt") << frozen;
            std::ofstream(out / "design.sha256") << hex(frozen) << '\n';
            for (unsigned f = 0; f < 3; ++f)
                for (unsigned v = 0; v < 3; ++v) {
                    const auto dir = out / name(f, v);
                    std::filesystem::create_directory(dir);
                    std::ofstream(dir / "binding.txt") << nf::binding(config(f, v, model));
                }
            return 0;
        }
        if (command != "run" || read(out / "design.txt") != frozen ||
            read(out / "design.sha256") != hex(frozen) + "\n")
            throw std::runtime_error("panel predeclared design changed");
        const auto cfg = config(family, variant, model);
        const auto dir = out / name(family, variant);
        if (!((variant == 2 && family <= 2) || (variant == 1 && family == 1)))
            throw std::runtime_error("panel070 fixed subset");
        if (read(dir / "binding.txt") != nf::binding(cfg) ||
            std::filesystem::exists(dir / "result.json"))
            throw std::runtime_error("panel case binding or repeated case");
        resource(out);
        Observer obs{};
        obs.learned = variant == 2;
        obs.model = provenance::sha256(model);
        if (obs.learned) {
            obs.stream.open(dir / "score.csv");
            obs.stream.imbue(std::locale::classic());
            obs.stream << std::setprecision(17)
                       << "tick,available,bid,ask,bid_size,ask_size,eligible,reason,origin,mean,"
                          "variance,q10,q50,q90,support,published,valid_until,features_at,"
                          "observation,based_on_event,features_valid,x0,x1,x2,x3\n";
        }
        obs.decisions.open(dir / "decisions.csv");
        obs.decisions.imbue(std::locale::classic());
        obs.decisions
            << std::setprecision(17)
            << "tick,intent_at,post_at,forecast_known,status,decision_id,created,forecast_status,"
               "risk_status,native_status,risk_version,post_risk_version,current,account_current,"
               "candidate,target,lower,upper,step,base_reason,actual_reason,mean,ambiguity,"
               "variance,gamma,buy_entry,sell_entry,readjustment,long_exit,short_exit,borrow,"
               "folded_ambiguity,may_increase,may_reduce,native_remaining,suggested,pending,"
               "submitted,published_objective,consistent,best,hold,best_objective,no_cost_gain,no_"
               "risk_gain,no_ambiguity_gain,costs_block,risk_blocks,ambiguity_blocks,economic_hold,"
               "execution_blocked,flat_thresholds,long_threshold,short_threshold,plus_one,minus_"
               "one,already_reached,waiting_pending\n";
        nf::Driver driver(cfg, &Observer::step, &obs);
        obs.owner = &driver;
        for (unsigned i = 0; i < ns::total; ++i) {
            if (i % 256 == 0)
                resource(out);
            if (driver.step() != Status::ok || obs.failed)
                throw std::runtime_error("panel actor/calibration/IO failure");
        }
        const auto result = driver.finish();
        const auto m = obs.calibration.finish();
        if (!result.complete || result.status != Status::ok || m.status != Status::ok || obs.failed)
            throw std::runtime_error("panel incomplete case");
        std::ofstream summary(dir / "summary.json");
        qualification::family_output::report(summary, result.evaluation);
        std::ofstream f(dir / "result.json");
        f << std::setprecision(17) << "{\"family\":" << family << ",\"policy\":" << variant
          << ",\"quotes\":" << result.actor.quotes << ",\"submits\":" << result.actor.submits
          << ",\"filled\":" << result.actor.filled << ",\"quotes_sha256\":\""
          << provenance::hex(result.quotes) << "\",\"truth_sha256\":\""
          << provenance::hex(result.truth) << "\",\"final_sha256\":\""
          << provenance::hex(result.final_state) << "\",\"calibration_defined\":" << m.defined
          << ",\"requested\":" << m.requested << ",\"available\":" << m.available
          << ",\"mature\":" << m.mature << ",\"supported\":" << m.supported
          << ",\"unmature\":" << m.unmature << ",\"inside80\":" << m.inside80
          << ",\"zero_mse_all\":" << m.zero_mse_all
          << ",\"zero_mse_supported\":" << m.zero_mse_supported << ",\"bias\":" << m.bias
          << ",\"mse\":" << m.mse << ",\"variance\":" << m.variance
          << ",\"pinball10\":" << m.pinball10 << ",\"pinball50\":" << m.pinball50
          << ",\"pinball90\":" << m.pinball90 << "}\n";
        std::ofstream why(dir / "explanation.json");
        why << "{\"diagnosed\":" << obs.diagnosed << ",\"unavailable\":" << obs.unavailable
            << ",\"holds\":" << obs.holds << ",\"cost_blocks\":" << obs.cost_blocks
            << ",\"risk_blocks\":" << obs.risk_blocks
            << ",\"ambiguity_blocks\":" << obs.ambiguity_blocks << "}\n";
        obs.decisions.close();
        obs.stream.close();
        if (!obs.decisions || (obs.learned && !obs.stream))
            throw std::runtime_error("panel diagnostic close");
        f.close();
        if (!f)
            throw std::runtime_error("panel result write");
        std::cout << name(family, variant) << " complete\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
