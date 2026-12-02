#include "research/features.hpp"
#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <cmath>
#include <stdexcept>
#include <charconv>
#include <locale>
using namespace research;
template<class T>T number(const std::string& s){T v{};const auto [end,ec]=std::from_chars(s.data(),s.data()+s.size(),v);if(ec!=std::errc{}||end!=s.data()+s.size())throw std::runtime_error("numeric field");return v;}
double real(const std::string& s){std::istringstream in(s);in.imbue(std::locale::classic());double v{};in>>std::noskipws>>v;if(!in||!in.eof()||!std::isfinite(v))throw std::runtime_error("floating field");return v;}
int main(){try{std::string line;if(!std::getline(std::cin,line)||line!="local_timestamp,exchange_timestamp,generation,bid_e8,ask_e8,bid_qty_e8,ask_qty_e8,imbalance,ofi_normalized,log_depth_btc,reset,inferred_levels_total")throw std::runtime_error("schema");std::uint64_t previous_time=0;data::FeatureEngine engine({{1},{20000000}});std::uint64_t n=0,resets=0;while(std::getline(std::cin,line)){std::vector<std::string> f;std::istringstream in(line);for(std::string s;std::getline(in,s,',');)f.push_back(s);if(f.size()!=12)throw std::runtime_error("shape");auto local=number<std::uint64_t>(f[0]),ex=number<std::uint64_t>(f[1]),gen=number<std::uint64_t>(f[2]);auto bid=number<std::int64_t>(f[3]),ask=number<std::int64_t>(f[4]),bs=number<std::int64_t>(f[5]),as=number<std::int64_t>(f[6]);bool reset=f[10]=="1";if((f[10]!="0"&&f[10]!="1")||local<=previous_time)throw std::runtime_error("reset or timestamp");previous_time=local;if(bid%100||ask%100||local>UINT64_MAX/1000||ex>UINT64_MAX/1000)throw std::runtime_error("unit conversion");++n;resets+=reset;Observation q{{{1,gen,1},n,{ex*1000},{local*1000},Quality::valid,reset},{bid/100},{ask/100},{bs},{as}};const auto out=engine.observe(q,q.stamp.available);if(!out)throw std::runtime_error("pipeline feature rejected");const auto x=data::feature_vector(out.value);const auto close=[](double a,double b){return std::abs(a-b)<1e-12*(1+std::abs(a));};if(!x||!close(x.value[0],real(f[7]))||!close(x.value[2],real(f[8]))||!close(x.value[3],real(f[9])+std::log(1e8)))throw std::runtime_error("pipeline feature mismatch");}if(!n)throw std::runtime_error("empty");std::cout<<"{\"native_feature_states_verified\":"<<n<<",\"resets\":"<<resets<<",\"quantity_unit\":\"satoshi\",\"price_unit\":\"microUSD\"}\n";return 0;}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
