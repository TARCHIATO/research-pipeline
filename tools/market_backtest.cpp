#include "research/cost_policy.hpp"
#include "research/features.hpp"
#include "research/odd_forecast.hpp"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <locale>
#include <sstream>
#include <vector>
using namespace research;
constexpr std::uint64_t SECOND = 1000000, NS = 1000;
constexpr double LOT = .001, CAPITAL = 10000;
struct Quote {
  std::uint64_t t{};
  double bid{}, ask{}, bs{}, as{};
  data::FeatureState features{};
};
std::vector<std::string> split(const std::string &s) {
  std::vector<std::string> r;
  std::istringstream f(s);
  for (std::string x; std::getline(f, x, ',');)
    r.push_back(x);
  return r;
}
std::vector<Quote> load(const std::filesystem::path &p) {
  std::ifstream f(p);
  std::string line;
  if (!std::getline(f, line) ||
      !line.starts_with("local_timestamp,exchange_timestamp,generation,"))
    throw std::runtime_error("source header");
  data::FeatureEngine engine({{10000}, {1000000000}});
  std::vector<Quote> out;
  std::uint64_t seq = 0;
  while (std::getline(f, line)) {
    auto a = split(line);
    if (a.size() != 12)
      throw std::runtime_error("source shape");
    Quote q{};
    q.t = std::stoull(a[0]);
    auto bid = std::stoll(a[3]), ask = std::stoll(a[4]), bs = std::stoll(a[5]),
         as = std::stoll(a[6]);
    if (bid % 100 || ask % 100 || (!out.empty() && q.t <= out.back().t))
      throw std::runtime_error("source units/time");
    q.bid = static_cast<double>(bid) / 1e8;
    q.ask = static_cast<double>(ask) / 1e8;
    q.bs = static_cast<double>(bs) / 1e8;
    q.as = static_cast<double>(as) / 1e8;
    Observation o{{{1, std::stoull(a[2]), 1},
                   ++seq,
                   {std::stoull(a[1]) * NS},
                   {q.t * NS},
                   Quality::valid,
                   a[10] == "1"},
                  {bid / 100},
                  {ask / 100},
                  {bs},
                  {as}};
    auto state = engine.observe(o, o.stamp.available);
    if (!state)
      throw std::runtime_error("feature admission");
    q.features = state.value;
    out.push_back(q);
  }
  if (out.size() < 1000)
    throw std::runtime_error("short source");
  return out;
}
std::size_t after(const std::vector<Quote> &q, std::uint64_t t) {
  return static_cast<std::size_t>(
      std::lower_bound(
          q.begin(), q.end(), t,
          [](const Quote &x, std::uint64_t y) { return x.t < y; }) -
      q.begin());
}
std::size_t current(const std::vector<Quote> &q, std::uint64_t t) {
  auto i = static_cast<std::size_t>(
      std::upper_bound(
          q.begin(), q.end(), t,
          [](std::uint64_t x, const Quote &y) { return x < y.t; }) -
      q.begin());
  return i ? i - 1 : q.size();
}
std::uint64_t daystart(const std::vector<Quote> &q) {
  return q.front().t / (86400 * SECOND) * (86400 * SECOND);
}
std::vector<data::LabelRow> labels(const std::vector<Quote> &q) {
  std::vector<data::LabelRow> rows;
  auto start = daystart(q), end = start + 86400 * SECOND;
  std::uint64_t id = 0;
  for (auto t = start; t + 2 * SECOND < end; t += SECOND) {
    auto i = current(q, t);
    if (i == q.size() || t - q[i].t > SECOND)
      continue;
    auto en = after(q, t + 100000);
    if (en == q.size() || q[en].t > t + 600000)
      continue;
    auto due = q[en].t + SECOND;
    auto ex = after(q, due);
    if (ex == q.size() || q[ex].t > due + 500000 || q[ex].t >= end)
      continue;
    data::LabelRow r{};
    r.status = data::LabelStatus::mature;
    r.request = {++id, q[i].features, {t * NS}, i};
    r.basis_index = i;
    r.entry_index = en;
    r.exit_index = ex;
    r.entry_due = {(t + 100000) * NS};
    r.exit_due = {due * NS};
    r.mature_at = {q[ex].t * NS};
    r.mid_change_twice =
        q[ex].features.quote.bid.value + q[ex].features.quote.ask.value -
        q[en].features.quote.bid.value - q[en].features.quote.ask.value;
    rows.push_back(r);
  }
  return rows;
}
struct Trade {
  std::uint64_t decision{}, entry{}, exit{};
  double buy{}, sell{}, fee{}, pnl{}, mean{};
};
struct Scenario {
  double fee, slip;
};
constexpr std::array<Scenario, 5> scenarios{
    {{0, 0}, {5, 0}, {20, 0}, {40, 0}, {5, 1}}};
void run(const std::vector<Quote> &q, const learning::Model &m,
         const std::string &day, unsigned policy, Scenario scenario,
         const std::filesystem::path &out, std::ostream &summary) {
  const auto start = daystart(q), end = start + 86400 * SECOND;
  const double rate = scenario.fee / 10000, slip = scenario.slip / 10000;
  std::vector<Trade> trades;
  double cash = CAPITAL;
  std::uint64_t free_at = start, decisions = 0, available = 0,
                entry_timeout = 0, liquidity = 0, censored = 0;
  const auto name = day + "_p" + std::to_string(policy) + "_fee" +
                    std::to_string(static_cast<int>(scenario.fee)) + "_s" +
                    std::to_string(static_cast<int>(scenario.slip));
  for (auto t = start; t < end - 120 * SECOND; t += SECOND) {
    if (t < free_at)
      continue;
    auto i = current(q, t);
    if (i == q.size() || t - q[i].t > SECOND)
      continue;
    ++decisions;
    double mean = 0, variance = 0;
    bool buy = false;
    if (policy == 2) {
      if (!trades.empty())
        break;
      buy = true;
    } else {
      auto f = odd_forecast::predict(m, q[i].features, {t * NS});
      if (!f) {
        if (f.status != Status::stale && f.status != Status::unavailable)
          throw std::runtime_error("prediction failed");
        continue;
      }
      ++available;
      mean = f.value.mean;
      variance = f.value.variance;
      buy = mean > 0;
      if (policy == 0) {
        Forecast forecast{};
        forecast.mean_change = mean * LOT;
        forecast.variance = variance * LOT * LOT;
        forecast.ambiguity = .001;
        forecast.horizon = {1000000000};
        auto touch = (q[i].ask - q[i].bid) * .5 * LOT;
        auto charge = (q[i].ask + q[i].bid) * .5 * LOT * (rate + slip);
        ResolvedCosts costs{Status::ok,     Mode::directional, {1000000000},
                            touch + charge, touch + charge,    0,
                            touch + charge, touch + charge,    0};
        double hold = cost_objective({0}, {0}, forecast, .1, costs),
               utility = cost_objective({1}, {0}, forecast, .1, costs);
        buy = utility > hold;
      }
    }
    if (!buy)
      continue;
    auto en = after(q, t + 100000);
    if (en == q.size() || q[en].t > t + 600000) {
      ++entry_timeout;
      continue;
    }
    if (LOT > q[en].as * .1) {
      ++liquidity;
      continue;
    }
    double price = q[en].ask * (1 + slip), entrycost = price * LOT * (1 + rate);
    if (cash < entrycost + price * LOT * rate)
      continue;
    auto ex = after(q, policy == 2 ? end - 60 * SECOND : q[en].t + SECOND);
    while (ex < q.size() && LOT > q[ex].bs * .1)
      ++ex;
    if (ex == q.size() || q[ex].t >= end) {
      ++censored;
      throw std::runtime_error("unclosed position: performance not qualified");
    }
    double sell = q[ex].bid * (1 - slip), fee = LOT * (price + sell) * rate,
           pnl = LOT * (sell - price) - fee;
    trades.push_back({t, q[en].t, q[ex].t, price, sell, fee, pnl, mean});
    cash += pnl;
    free_at = q[ex].t + 1;
  }
  std::ofstream log(out / (name + "_trades.csv"));
  log << std::setprecision(17) << "decision,entry,exit,buy,sell,fee,pnl,mean\n";
  for (const auto &tr : trades)
    log << tr.decision << ',' << tr.entry << ',' << tr.exit << ',' << tr.buy
        << ',' << tr.sell << ',' << tr.fee << ',' << tr.pnl << ',' << tr.mean
        << '\n';
  // Reconstruct the account at every BBO; orders only execute at observed
  // quotes.
  std::vector<double> equity;
  equity.reserve(q.size());
  std::size_t next = 0;
  bool held = false;
  double ledger = CAPITAL, peak = CAPITAL, mdd = 0, ddusd = 0, fees = 0;
  for (const auto &tr : trades)
    fees += tr.fee;
  for (const auto &quote : q) {
    while (next < trades.size()) {
      const auto &tr = trades[next];
      if (!held && tr.entry <= quote.t) {
        ledger -= LOT * tr.buy * (1 + rate);
        held = true;
      }
      if (held && tr.exit <= quote.t) {
        ledger += LOT * tr.sell * (1 - rate);
        held = false;
        ++next;
      } else
        break;
    }
    double eq = ledger + (held ? LOT * quote.bid * (1 - slip) * (1 - rate) : 0);
    peak = std::max(peak, eq);
    ddusd = std::max(ddusd, peak - eq);
    mdd = std::max(mdd, (peak - eq) / peak);
    equity.push_back(eq);
  }
  if (held || next != trades.size() || std::abs(ledger - cash) > 1e-6)
    throw std::runtime_error("ledger reconciliation");
  std::ofstream marks(out / (name + "_minutes.csv"));
  marks << std::setprecision(17) << "timestamp,equity,return\n";
  double last = CAPITAL;
  std::vector<double> returns;
  for (unsigned j = 1; j <= 1440; ++j) {
    auto at = start + j * 60 * SECOND;
    auto i = current(q, at);
    double eq = i == q.size() ? CAPITAL : equity[i];
    double ret = eq / last - 1;
    last = eq;
    returns.push_back(ret);
    marks << at << ',' << eq << ',' << ret << '\n';
  }
  double mu = 0;
  for (auto r : returns)
    mu += r;
  mu /= 1440;
  double sum = 0;
  for (auto r : returns)
    sum += (r - mu) * (r - mu);
  double sd = std::sqrt(sum / 1439);
  double lr = sum / 1440;
  for (unsigned lag = 1; lag <= 5; ++lag) {
    double covariance = 0;
    for (unsigned j = lag; j < 1440; ++j)
      covariance += (returns[j] - mu) * (returns[j - lag] - mu);
    lr += 2 * (1 - static_cast<double>(lag) / 6) * covariance / 1440;
  }
  bool defined = !censored && sd > 0;
  double sharpe = defined ? mu / sd : 0;
  double annual = sharpe * std::sqrt(365.0 * 1440);
  double hac =
      defined && lr > 0 ? mu / std::sqrt(lr) * std::sqrt(365.0 * 1440) : 0;
  double maxhold = 0;
  for (const auto &tr : trades)
    maxhold =
        std::max(maxhold, static_cast<double>(tr.exit - tr.entry) / SECOND);
  summary << std::setprecision(17) << day << ',' << policy << ','
          << scenario.fee << ',' << scenario.slip << ',' << decisions << ','
          << available << ',' << trades.size() << ',' << cash - CAPITAL << ','
          << fees << ',' << ddusd << ',' << mdd << ',' << defined << ','
          << sharpe << ',' << annual << ',' << hac << ',' << (defined && lr > 0) << ',' << entry_timeout
          << ',' << liquidity << ',' << censored << ',' << maxhold << '\n';
}
int main(int argc, char **argv) {
  try {
    if (argc != 3)
      return 2;
    const std::filesystem::path inputs = argv[1], out = argv[2];
    if (std::filesystem::exists(out))
      throw std::runtime_error("fresh output required");
    std::filesystem::create_directories(out);
    auto train = load(inputs / "2026-08-01.csv");
    auto rows = labels(train);
    learning::TrainingConfig c{};
    c.split = {{1788220800000000000ULL},
               {1790812800000000000ULL},
               {1793491200000000000ULL},
               {0}};
    c.available = {1785628800000000000ULL};
    c.version = 76;
    c.tick = {10000};
    c.labels = {{100000000}, {1000000000}, {500000000}, {60000000000ULL}, {0}};
    auto fitted = odd_forecast::fit(rows, c);
    if (!fitted)
      throw std::runtime_error(
          "market fit rejected " +
          std::to_string(static_cast<unsigned>(fitted.status)));
    auto model = odd_forecast::encode(fitted.value);
    std::ofstream(out / "model.txt") << model;
    std::ofstream data(out / "train.csv");
    data << std::setprecision(17) << "x0,x1,x2,x3,y\n";
    for (const auto &r : rows) {
      auto x = data::feature_vector(r.request.features);
      for (auto value : x.value)
        data << value << ',';
      data << static_cast<double>(r.mid_change_twice) / 2000000 << '\n';
    }
    data.close();
    std::ofstream metrics(out / "metrics.csv");
    metrics
        << "day,policy,fee_bps,slippage_bps,decisions,available,trades,pnl_usd,"
           "fees_usd,max_drawdown_usd,max_drawdown_fraction,sharpe_defined,"
           "sharpe_minute,sharpe_naive_annual,sharpe_hac5_annual,hac_defined,entry_"
           "timeouts,liquidity_rejections,censored,max_hold_seconds\n";
    for (auto day : {"2026-09-01", "2026-10-01"}) {
      auto q = load(inputs / (std::string(day) + ".csv"));
      for (auto scenario : scenarios)
        for (unsigned p = 0; p < 3; ++p)
          run(q, fitted.value, day, p, scenario, out, metrics);
      std::cout << day << " complete\n";
    }
    return 0;
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    return 1;
  }
}
