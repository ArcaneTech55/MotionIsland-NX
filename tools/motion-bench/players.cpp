// Who is which player: every rule of source/motion/joycon_players.h, then random connecting and disconnecting.
// Copyright (C) 2026 MotionIsland NX contributors. GPL-3.0-only.
#include <cstdio>
#include <cstdlib>
#include <random>
#include <utility>
#include <set>
#include <string>
#include "joycon_players.h"
using namespace players;
// The console: Joy-Cons with an identity on system numbers. Merge, swap and loss as HID does them.
struct Sys { int l[5],r[5],w[5]; Sys(){for(int i=0;i<5;++i)l[i]=r[i]=w[i]=0;}
  Seen seen()const{Seen s;for(int i=0;i<5;++i)s[i]=w[i]?kWhole:l[i]&&r[i]?kPair:l[i]?kLeft:r[i]?kRight:kNone;return s;}
  int firstFree(){for(int i=0;i<4;++i)if(!l[i]&&!r[i]&&!w[i])return i;return -1;}
  void left(int id){int f=firstFree();if(f>=0)l[f]=id;} void right(int id){int f=firstFree();if(f>=0)r[f]=id;}
  void drop(int id){for(int i=0;i<5;++i){if(l[i]==id)l[i]=0;if(r[i]==id)r[i]=0;if(w[i]==id)w[i]=0;}}
  bool run(const Order&o,bool ok=true){ if(!ok)return false; if(o.kind==Order::kMerge){ if((l[o.a]&&l[o.b])||(r[o.a]&&r[o.b])||w[o.a]||w[o.b])return false; l[o.a]+=l[o.b];r[o.a]+=r[o.b];l[o.b]=r[o.b]=0; } if(o.kind==Order::kSwap){std::swap(l[o.a],l[o.b]);std::swap(r[o.a],r[o.b]);std::swap(w[o.a],w[o.b]);} return true; }
};
int bad=0; void need(bool v,const char*what){ if(!v){++bad;printf("FAIL %s\n",what);} }
int settle(Table&t,Sys&s,bool mergeOk=true,bool swapOk=true){ for(int n=0;n<40;++n){ Order o=t.Look(s.seen()); if(o.kind==Order::kNothing)return n; t.Done(o,s.run(o,o.kind==Order::kMerge?mergeOk:swapOk)); } need(false,"never settles"); return 40; }
bool is(const Table&t,const Sys&s,int p,int L,int R){ const auto&q=t.player[p]; return q.in&&q.here&&s.l[q.at]==L&&s.r[q.at]==R; }
int main(){
  { Table t;Sys s;s.left(11);settle(t,s);s.right(12);settle(t,s);need(is(t,s,0,11,12)&&!t.player[1].in,"left then right: one player"); }
  { Table t;Sys s;s.right(12);s.left(11);settle(t,s);need(is(t,s,0,11,12),"both at once: one player"); 
    s.drop(12);settle(t,s);need(is(t,s,0,11,0),"remote lost: player keeps the other");s.right(12);settle(t,s);need(is(t,s,0,11,12)&&!t.player[1].in,"remote back: pair again");
    s.drop(11);s.drop(12);settle(t,s);need(t.player[0].in&&!t.player[0].here,"asleep: place kept");s.left(11);settle(t,s);s.right(12);settle(t,s);need(is(t,s,0,11,12)&&!t.player[1].in,"awake: same player"); }
  { Table t;Sys s;s.l[0]=11;s.r[0]=12;s.l[1]=21;s.r[1]=22;settle(t,s);need(is(t,s,0,11,12)&&is(t,s,1,21,22),"two system pairs: two players");
    s.drop(11);s.drop(12);settle(t,s);need(!t.player[0].here&&is(t,s,1,21,22),"player 1 away: player 2 stays player 2"); s.r[0]=12;s.l[0]=11;settle(t,s);need(is(t,s,0,11,12)&&is(t,s,1,21,22),"player 1 back"); }
  { Table t;Sys s;s.r[0]=12;s.r[1]=22;settle(t,s);s.left(11);settle(t,s);need(is(t,s,0,11,12)&&is(t,s,1,0,22),"two rights, then a left: Nunchuk of player 1"); s.left(21);settle(t,s);need(is(t,s,1,21,22),"second left: Nunchuk of player 2"); }
  { Table t;t.pairUp=false;Sys s;s.right(12);s.left(11);settle(t,s);need(is(t,s,0,0,12)&&is(t,s,1,11,0),"one each, as chosen"); s.drop(12);settle(t,s);s.right(12);settle(t,s);need(is(t,s,0,0,12)&&is(t,s,1,11,0),"one each: back to player 1"); t.Learn(); need(!t.pairUp,"learns one each"); }
  { Table t;Sys s;s.w[0]=1;s.r[1]=22;settle(t,s);s.w[0]=0;s.drop(22);settle(t,s);s.right(22);settle(t,s);need(!t.player[0].here&&is(t,s,1,0,22),"both asleep, player 2 wakes first: still player 2"); s.w[0]=1;settle(t,s);need(t.player[0].here&&is(t,s,1,0,22),"then player 1"); }
  { Table t;Sys s;s.w[4]=1;settle(t,s);need(t.player[0].at==4,"handheld is player 1");s.w[4]=0;s.l[0]=11;s.r[0]=12;settle(t,s);need(is(t,s,0,11,12)&&!t.player[1].in,"taken off the console: still player 1");s.drop(11);s.drop(12);s.w[4]=1;settle(t,s);need(t.player[0].here&&t.player[0].at==4&&!t.player[1].in,"put back"); }
  { Table t;Sys s;s.r[2]=12;settle(t,s);need(t.player[0].at==0,"lights: player 1 is number 1"); }
  { Table t;Sys s;s.r[0]=12;s.l[1]=11;for(int i=0;i<4;++i)settle(t,s,false,true);need(is(t,s,0,0,12)&&is(t,s,1,11,0),"a refused merge gives two players, no loop"); }
  { Table t;Sys s;s.r[2]=12;settle(t,s,true,false);need(is(t,s,0,0,12),"a refused swap changes nothing"); }
  { Table t;Sys s;s.r[0]=12;s.l[1]=11;t.ignored[1]=true;settle(t,s);need(is(t,s,0,0,12)&&!t.player[1].in,"taken off the list stays off"); s.drop(11);settle(t,s);s.left(11);settle(t,s);need(is(t,s,0,11,12),"until it reconnects"); }
  // Random evenings: whoever stays connected never changes player, no controller has two players, nobody is left out.
  long steps=0; for(int seed=0;seed<20000;++seed){ std::mt19937 g(seed); Table t;t.pairUp=g()%4!=0;Sys s; std::set<int> on; std::string how;
    for(int e=0;e<14;++e){ int id=1+g()%8; bool left=id%2; if(on.count(id)){s.drop(id);on.erase(id);} else { int f=s.firstFree(); if(f<0)continue; (left?s.l:s.r)[f]=id; on.insert(id);} 
      int before[9]; for(int c=1;c<9;++c){before[c]=-1;for(int p=0;p<4;++p)if(t.player[p].in&&t.player[p].here&&(s.l[t.player[p].at]==c||s.r[t.player[p].at]==c))before[c]=p;}
      settle(t,s);++steps; int owners[5]={}; for(int p=0;p<4;++p)if(t.player[p].in&&t.player[p].here)owners[t.player[p].at]++; for(int i=0;i<5;++i){ if(owners[i]>1)need(false,"one controller, two players"); bool any=s.l[i]||s.r[i]; int n=0;for(auto&p:t.player)n+=p.in&&p.here; if(any&&!owners[i]&&n<4)need(false,"a controller without a player"); }
      for(int c:on){ int now=-1;for(int p=0;p<4;++p)if(t.player[p].in&&t.player[p].here&&(s.l[t.player[p].at]==c||s.r[t.player[p].at]==c))now=p; if(before[c]>=0&&c!=id&&now!=before[c])need(false,"a connected player changed number"); }
      for(int p=0;p<4;++p)if(t.player[p].in&&t.player[p].here&&t.player[p].at!=p)need(false,"lights differ from the player"); if(bad>5)return 1; } }
  printf("%s, %ld random changes\n",bad?"FAILED":"all right",steps); return bad!=0; }
