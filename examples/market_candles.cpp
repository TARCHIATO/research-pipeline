#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <vector>
struct Bar {std::int64_t t;double o,h,l,c,v;};
int main(int argc,char**argv){try{
 if(argc!=4)return 2;std::ifstream in(argv[1]);if(!in)throw std::runtime_error("missing input");std::string line;std::getline(in,line);std::vector<Bar> bars;
 while(std::getline(in,line)){std::replace(line.begin(),line.end(),',',' ');std::istringstream s(line);Bar b{};if(!(s>>b.t>>b.o>>b.h>>b.l>>b.c>>b.v)||!std::isfinite(b.o+b.h+b.l+b.c+b.v)||b.l>std::min(b.o,b.c)||b.h<std::max(b.o,b.c)||b.v<=0||(!bars.empty()&&b.t<=bars.back().t))throw std::runtime_error("invalid bar");bars.push_back(b);}
 const auto a=std::stoll(argv[2]),b=std::stoll(argv[3]);if(a>=b)throw std::runtime_error("boundaries");long double xx=0,xy=0;std::uint64_t n=0;
 for(std::size_t i=1;i<bars.size();++i){const auto& p=bars[i-1];const auto& q=bars[i];if(q.t-p.t!=300||q.t+300>a)continue;const auto x=p.c-p.o,y=q.c-q.o;xx+=x*x;xy+=x*y;++n;}
 if(n<128||xx<=0)throw std::runtime_error("insufficient train");const double rms=std::sqrt(static_cast<double>(xx/n));const double beta=static_cast<double>(xy/xx)/(1+.001);
 std::cout<<std::setprecision(17)<<"fold,n,coefficient,train_rms,mse,zero_mse,bias,sign_count,signed_change_mean\n";
 for(unsigned fold=0;fold<3;++fold){long double mse=0,zero=0,bias=0,gain=0;std::uint64_t count=0,signs=0;for(std::size_t i=1;i<bars.size();++i){const auto& p=bars[i-1];const auto& q=bars[i];if(q.t-p.t!=300)continue;const auto f=q.t<a?0U:q.t<b?1U:2U;const auto end=f==0?a:f==1?b:INT64_MAX;if(f!=fold||q.t+300>end)continue;const double y=q.c-q.o,pred=beta*(p.c-p.o);mse+=(pred-y)*(pred-y);zero+=y*y;bias+=pred-y;++count;if(pred!=0){gain+=(pred>0?1:-1)*y;++signs;}}
 if(!count)throw std::runtime_error("empty fold");std::cout<<fold<<','<<count<<','<<beta<<','<<rms<<','<<static_cast<double>(mse/count)<<','<<static_cast<double>(zero/count)<<','<<static_cast<double>(bias/count)<<','<<signs<<','<<(signs?static_cast<double>(gain/signs):0)<<'\n';}
 return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
