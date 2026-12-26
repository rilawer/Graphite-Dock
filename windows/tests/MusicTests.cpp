#include "music/MusicRules.h"
#include <cstdlib>
#include <iostream>

static int checks;
static void check(bool result) {
    ++checks;
    if(!result) { std::cerr<<"Music check failed "<<checks<<"\n";std::exit(1); }
}
int main() {
    using namespace music;
    Target player{L"Player",L"Family!Music",L"Player.exe",L""};
    std::vector<Source> sources{{L"Browser.exe",true},{L"player.exe",false}};
    check(selectSource(player,{})==-1);
    check(selectSource(player,{{L"Browser.exe",true}})==-1);
    check(selectSource(player,sources)==1);
    check(selectSource(player,{{L"C:\\Music\\PLAYER.EXE",false}})==0);
    check(selectSource(player,{{L"WebPlayer.exe",true}})==-1);
    sources.push_back({L"Player.EXE",true});
    check(selectSource(player,sources)==2);
    sources.push_back({L"Family!Music",false});
    check(selectSource(player,sources)==3);
    player.source=L"browser.EXE";
    check(selectSource(player,sources)==0);
    sources.erase(sources.begin());
    check(selectSource(player,sources)==-1);
    check(selectSource({},sources)==-1);
    check(timestamp(-1)==L"0:00" && timestamp(61)==L"1:01" && timestamp(3600)==L"60:00");
    for(int origin:{-1920,0,1920}) for(int dpi:{96,120,144,168,192}) {
        int w=376*dpi/96,h=286*dpi/96,gap=12*dpi/96;
        Bounds screen{origin,0,origin+1920,1040};
        for(long at=0;at<962;at+=13) for(int edge=0;edge<4;++edge) {
            long x=origin+(edge==0?0:edge==1?1860:at);
            long y=edge==2?0:edge==3?980:at;
            auto p=place(screen,{x,y,x+60,y+60},edge<2,w,h,gap);
            check(p.x>=origin && p.y>=0 && p.x+w<=origin+1920 && p.y+h<=1040);
            check(p.x+w<=x || p.x>=x+60 || p.y+h<=y || p.y>=y+60);
        }
    }
    std::cout<<checks<<" music and panel checks OK\n";
}
