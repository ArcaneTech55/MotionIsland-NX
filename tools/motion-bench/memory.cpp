// WuhuMotion NX motion benchmark. GPL-3.0-only. See README.md here.
// joycon_memory.h: late answers, damaged files, 40 Joy-Cons, two threads at once.
#include "joycon_memory.h"
#include <thread>
#include <chrono>
#include <cassert>
#undef assert
#define assert(x) do { if(!(x)) { std::printf("FAILED line %d: %s\n",__LINE__,#x); return 1; } } while(0)
using namespace known; using fusion::V3;
static bool near_(V3 a,V3 b,float e=2e-6f){return fusion::Norm(a-b)<e;}
int main(){ std::remove("memory_test.cfg");
  { Memory m; auto who=[](int w,int s)->uint64_t{return 100+w*2+s;}; V3 b; m.Serve("memory_test.cfg",who); assert(!m.Take(0,b));
    assert(m.Attached(0,0,1,1)); assert(m.Attached(1,1,0,1)); m.Serve("memory_test.cfg",who); assert(!m.Take(0,b));
    m.Measured(0,{.002f,-.001f,.003f}); m.Measured(1,{-.004f,0,.001f}); m.Serve("memory_test.cfg",who); assert(m.book.Find(101,1)&&m.book.Find(102,1)&&!m.book.Find(101,0)); }
  { Memory m; int calls=0; auto who=[&](int w,int s)->uint64_t{return ++calls<4?0:100+w*2+s;}; V3 b; m.Attached(2,1,0,1); for(int i=0;i<6;++i) m.Serve("memory_test.cfg",who); // answers late, other player
    assert(m.Take(2,b)&&near_(b,{-.004f,0,.001f})&&!m.Take(2,b)); 
    m.Measured(2,{-.005f,0,.001f}); m.Serve("memory_test.cfg",who); assert(near_(m.book.Find(102,1)->bias,{-.0045f,0,.001f})); assert(near_(m.book.Find(101,1)->bias,{.002f,-.001f,.003f}));
    m.Attached(2,0,1,1); m.Measured(2,{.03f,0,0}); m.Serve("memory_test.cfg",who); m.Serve("memory_test.cfg",who); assert(near_(m.book.Find(101,1)->bias,{.03f,0,0})); assert(near_(m.book.Find(102,1)->bias,{-.0045f,0,.001f})); }
  { FILE*f=std::fopen("memory_test.cfg","a"); std::fputs("joycon 00000000000000ff mode 1 drift nan 0 0 end\njoycon 00000000000000fe mode 1 drift 5 0 0 end\ngarbage\njoycon 00000000000000fd mode 1 drift 0.0",f); std::fclose(f); Book b; b.Read("memory_test.cfg"); assert(b.Find(101,1)&&b.Find(102,1)&&!b.Find(255,1)&&!b.Find(254,1)&&!b.Find(253,1));
    for(int i=1;i<40;++i) b.Learn(1000+i,1,{.001f,0,0}); assert(b.list[0].id==1039&&!b.Find(101,1)); }
  { Memory m; std::atomic<bool> stop{false}; std::thread t([&]{while(!stop)m.Serve("memory_test2.cfg",[](int w,int s)->uint64_t{return 500+w*2+s;});}); double worst=0; int took=0; // two threads at once
    for(int i=0;i<200000;++i){auto a=std::chrono::steady_clock::now(); int c=i&3; if(i%50<4)m.Attached(c,c,c&1,1); V3 b; took+=m.Take(c,b); m.Measured(c,{.001f*(c+1),0,0}); worst=std::max(worst,std::chrono::duration<double>(std::chrono::steady_clock::now()-a).count());} stop=true;t.join();
    for(int c=0;c<4;++c){auto*e=m.book.Find(500+c*2+(c&1),1); assert(e&&near_(e->bias,{.001f*(c+1),0,0}));} std::printf("two threads: %d notes taken, longest call %.2f ms\n",took,worst*1000); }
  std::remove("memory_test.cfg"); std::remove("memory_test2.cfg"); std::puts("memory ok"); }
