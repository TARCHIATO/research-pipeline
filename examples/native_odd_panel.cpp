#include "../scenarios/family_output.hpp"
#include "research/build.hpp"
#include "research/decision_explanation.hpp"
#include "research/native_calibration.hpp"
#include "research/native_design.hpp"
#include "research/native_run.hpp"
#include "research/odd_native.hpp"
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
    "ac28dcb86a1ed98fba8fd13f3597839cbd17d95e1385fcca8c68d86bd58921d3";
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
struct Models {
    std::string baseline, wrapper;
    odd_native::Binding odd;
};
Models load_models(const std::filesystem::path& inputs) {
    const auto receipt = read(inputs / "delivery_integrity.json");
    if (hex(receipt) != receipt_sha)
        throw std::runtime_error("panel072 receipt binding");
    Models m{};
    m.baseline = read(inputs / "public-release/baseline.model", 16384);
    m.wrapper = read(inputs / "public-release/odd.model", 16384);
    for (const auto& [name, bytes] : std::array<std::pair<std::string_view, std::string_view>, 2>{
             {{"public-release/baseline.model", m.baseline},
              {"public-release/odd.model", m.wrapper}}})
        if (receipt.find("\"" + std::string(name) + "\": \"" + hex(bytes) + "\"") == receipt.npos)
            throw std::runtime_error("panel072 model membership");
    if (hex(m.baseline) != "a4b97944d4951ed70b7fd0985ed2257bba7f69b76c4404afe9d5d07fb399174b")
        throw std::runtime_error("panel baseline mismatch");
    m.odd = odd_native::prepare(m.wrapper, epoch);
    const auto decoded = odd_forecast::decode(m.wrapper);
    if (!decoded || decoded.value.normalizer.count != 106800 ||
        decoded.value.normalizer.training_until.value != 1176635000205ULL ||
        decoded.value.config.available.value != 2000000000000ULL)
        throw std::runtime_error("panel real candidate fit binding");
    return m;
}
bool selected(unsigned family, unsigned policy) {
    return family <= 2 && (policy == 2 || policy == 3 || (family == 1 && policy == 1));
}
nf::Config config(unsigned family, unsigned variant, const Models& model) {
    if (!selected(family, variant))
        throw std::invalid_argument("panel073 fixed registry");
    nf::Config cfg{};
    cfg.source = {static_cast<ns::Family>(family), 1, epoch};
    cfg.variant = variant == 1 ? nf::Variant::tracking4 : nf::Variant::learned4;
    if (variant == 3)
        cfg.model = model.odd.forecast;
    else if (variant == 2) {
        cfg.model.enabled = true;
        cfg.model.model_size = static_cast<std::uint16_t>(model.baseline.size());
        std::copy(model.baseline.begin(), model.baseline.end(), cfg.model.model.begin());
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
std::string design(const Models& models) {
    std::string b = "RPNATIVEODDPANEL073\npublic_diagnostic_only "
                    "no_private_campaign_no_selection_no_refit\nsource " +
                    std::string(source_hash) + "\nbuild " + build_contract_hash + "\nreceipt072 " +
                    std::string(receipt_sha) + "\nbaseline " + hex(models.baseline) +
                    "\nodd_wrapper " + hex(models.wrapper) + "\nodd_payload " +
                    provenance::hex(models.odd.payload) + "\n";
    b += "fixed7cells three_known_public_families_ordinal1_epoch3000000000000 "
         "baseline2_and_odd3_all_families tracking1_persistent_only "
         "same_capital_costs_financing_risk_closeout no_threshold_or_exposure_rescaling\n";
    for (unsigned f = 0; f < 3; ++f) {
        const auto baseline = native_actor::source_profile(nf::actor_config(config(f, 2, models)));
        auto candidate = native_actor::source_profile(nf::actor_config(config(f, 3, models)));
        candidate.forecast = baseline.forecast;
        candidate.account.published_forecast = baseline.account.published_forecast;
        if (encode_source_config(candidate).value.bytes !=
            encode_source_config(baseline).value.bytes)
            throw std::runtime_error("panel controls differ");
    }
    b += std::string(odd_native::contract) + std::string(nc::contract) +
         std::string(decision_explanation::contract);
    for (unsigned f = 0; f < 3; ++f)
        for (unsigned v = 1; v <= 3; ++v)
            if (selected(f, v))
                b += name(f, v) + " " + hex(nf::binding(config(f, v, models))) + "\n";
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
        const auto model = load_models(inputs);
        const auto frozen = design(model);
        if (command == "prepare") {
            if (std::filesystem::exists(out))
                throw std::runtime_error("panel new output required");
            resource(out.parent_path());
            std::filesystem::create_directories(out);
            std::ofstream(out / "baseline.model") << model.baseline;
            std::ofstream(out / "odd.model") << model.wrapper;
            std::ofstream(out / "odd-native.model") << model.odd.forecast.artifact();
            std::ofstream(out / "design.txt") << frozen;
            std::ofstream(out / "design.sha256") << hex(frozen) << '\n';
            for (unsigned f = 0; f < 3; ++f)
                for (unsigned v = 1; v <= 3; ++v) {
                    if (!selected(f, v))
                        continue;
                    const auto dir = out / name(f, v);
                    std::filesystem::create_directory(dir);
                    std::ofstream(dir / "binding.txt") << nf::binding(config(f, v, model));
                }
            return 0;
        }
        if (command != "run" || read(out / "design.txt") != frozen ||
            read(out / "design.sha256") != hex(frozen) + "\n")
            throw std::runtime_error("panel predeclared design changed");
        if (read(out / "baseline.model") != model.baseline ||
            read(out / "odd.model") != model.wrapper ||
            read(out / "odd-native.model") != model.odd.forecast.artifact())
            throw std::runtime_error("panel exported model changed");
        const auto cfg = config(family, variant, model);
        const auto dir = out / name(family, variant);
        if (!selected(family, variant))
            throw std::runtime_error("panel073 fixed subset");
        if (read(dir / "binding.txt") != nf::binding(cfg) ||
            std::filesystem::exists(dir / "result.json"))
            throw std::runtime_error("panel case binding or repeated case");
        resource(out);
        Observer obs{};
        obs.learned = variant >= 2;
        if (obs.learned) {
            obs.model = provenance::sha256(cfg.model.artifact());
            obs.version = learning::decode_model(cfg.model.artifact()).value.config.version;
        }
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
