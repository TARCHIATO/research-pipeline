#ifndef CORE_METHOD_TRACE_H
#define CORE_METHOD_TRACE_H
#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <string_view>
namespace core::method_trace {
struct Stat { const char* name{}; uint64_t calls{}, inclusive{}, exclusive{}; };
struct Edge { uint16_t parent{}, child{}; uint64_t calls{}; };
inline Stat stats[256]{}; inline Edge edges[1024]{}; inline uint16_t stat_count=0,edge_count=0;
inline thread_local bool enabled=false; inline thread_local uint16_t ids[128]{},depth=0; inline thread_local uint64_t starts[128]{},children[128]{};
inline uint64_t now() noexcept { return (uint64_t)std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
inline uint16_t id(const char*n) noexcept { for(uint16_t i=0;i<stat_count;++i)if(std::string_view(stats[i].name)==n)return i; if(stat_count==256)return 0;stats[stat_count].name=n;return stat_count++; }
inline void edge(uint16_t p,uint16_t c) noexcept { for(uint16_t i=0;i<edge_count;++i)if(edges[i].parent==p&&edges[i].child==c){++edges[i].calls;return;}if(edge_count<1024)edges[edge_count++]={p,c,1}; }
class Scope { uint16_t id_;bool active_;public:explicit Scope(const char*n)noexcept:id_(id(n)),active_(enabled&&depth<128){if(!active_)return;if(depth)edge(ids[depth-1],id_);ids[depth]=id_;starts[depth]=now();children[depth]=0;++depth;}~Scope()noexcept{if(!active_)return;auto t=now()-starts[depth-1],e=t-children[depth-1];++stats[id_].calls;stats[id_].inclusive+=t;stats[id_].exclusive+=e;--depth;if(depth)children[depth-1]+=t;}};
inline void report(std::ostream&o,std::string_view stage){uint64_t total=0;for(uint16_t i=0;i<stat_count;++i)total+=stats[i].inclusive;o<<"\nMETHOD PROFILE (exact) — "<<stage<<"\nmethod                                                        calls      self(ns)  total(ns)          %\n------------------------------------------------------------ ---------- ---------- ---------- ----------\n";bool used[256]{};for(uint16_t p=0;p<stat_count;++p){uint16_t b=256;for(uint16_t i=0;i<stat_count;++i)if(!used[i]&&(b==256||stats[i].inclusive>stats[b].inclusive))b=i;if(b==256)break;used[b]=true;auto& s=stats[b];auto n=std::string_view(s.name);bool show=stage=="all"||(stage=="decode"&&n.find("ItchDecoder")!=n.npos)||(stage=="book-update"&&(n.find("LobEngine")!=n.npos||n.find("PriceBook")!=n.npos||n.find("OrderMap")!=n.npos||n.find("OrderPool")!=n.npos))||(stage=="publish"&&n.find("publish")!=n.npos)||(stage=="parse"&&(n.find("PcapReader")!=n.npos||n.find("MappedFile")!=n.npos||n.find("extract")!=n.npos));if(show)o<<std::left<<std::setw(60)<<s.name<<std::right<<std::setw(10)<<s.calls<<std::setw(11)<<s.exclusive<<std::setw(11)<<s.inclusive<<std::setw(11)<<std::fixed<<std::setprecision(2)<<(total?100.0*s.inclusive/total:0.0)<<"\n";}o<<"\nCALL TREE / EXACT EDGES\n";for(uint16_t i=0;i<edge_count;++i)o<<"└── "<<stats[edges[i].parent].name<<" -> "<<stats[edges[i].child].name<<" ["<<edges[i].calls<<" calls]\n";}
}
#ifdef METHOD_PROFILE_ENABLED
#define METHOD_TRACE(name) ::core::method_trace::Scope method_trace_scope_##__LINE__(name)
#else
#define METHOD_TRACE(name) do{}while(false)
#endif
#endif
