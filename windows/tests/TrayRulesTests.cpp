#include "platform/TrayRules.h"
#include <cassert>
#include "ui/TrayClock.h"
#include "ui/TrayOptions.h"
struct Named {std::wstring name;};
int main(){
    using namespace tray;
    assert(clean(L"\n Telegram \r\n  Desktop  ")==L"Telegram Desktop");
    assert(clean(L" \t").empty());
    assert(artwork(L"Безопасное извлечение устройств и дисков")==Artwork::Eject);
    assert(artwork(L"Safely Remove Hardware and Eject Media")==Artwork::Eject);
    assert(artwork(L"NVIDIA Settings")==Artwork::Nvidia);
    assert(artwork(L"Безопасность Windows")==Artwork::Security);
    assert(explorerLabel(L"C:\\Windows\\EXPLORER.exe"));
    assert(explorerLabel(L"Проводник Windows"));
    assert(!explorerLabel(L"Process Explorer") && !explorerLabel(L"ExplorerPatcher"));
    for(auto hz:{60u,120u,144u,165u,240u}) {
        auto step=frameInterval(hz);
        double due=0;
        for(unsigned i=1;i<=hz;++i) {
            due=nextFrame(due,due?due+.25:1000,step);
            assert(std::abs(due-(1000+i*step))<.00001);
        }
        auto late=nextFrame(due,due+step*4.5,step);
        assert(std::abs(late-due-5*step)<.00001);
    }
    assert(frameInterval(0)==frameInterval(60));
    assert(elapsedFraction(1000,1000,165)==0 && elapsedFraction(1167,1000,165)==1);
    assert(elapsedFraction(1082.5,1000,165)==0.5f);
    assert(artwork(L"Other")==Artwork::Generic);
    assert(Options{}.topmost && !Options{}.automatic);
    for(const auto& opt:{Options{},Options{32,20,68,100,22,400,true,false,true},
            Options{16,8,44,0,0,0,false,true,true}}) assert(decode(encode(opt))==opt);
    for(auto line:{"","tray2","tray1 12 8 44 0 0 0 0 1 1","tray1 16 8 44 0 0 0 0 1 2",
            "tray1 16 8 44 0 0 0 0 1 0 trailing"}) assert(decode(line)==Options{});
    std::vector<Named> app{{L"Telegram"},{L"Steam"},{L"Steam"},{L"Steam Beta"}};
    assert(uniqueIndex(app,L"Steam")==-1);
    assert(uniqueIndex(app,L"Telegram")==0);
    assert(uniqueIndex(app,L"Steam Beta")==3);
    assert(uniqueIndex(app,L"")==-1 && uniqueIndex(app,L"Tele")==-1);
    assert(product(L"Telegram Desktop (2)")==Product::Telegram);
    assert(product(L"STEAM: Online")==Product::Steam);
    assert(product(L"Discord — Voice")==Product::Discord);
    assert(product(L"C:\\Apps\\AmneziaVPN.exe",true)==Product::Amnezia);
    assert(product(L"Discord Canary")==Product::Unknown);
    assert(product(L"Discord.exe")==Product::Discord);
    assert(product(L"SomeDiscord.exe")==Product::Unknown);
    assert(product(L"Steam — синхронизация")==Product::Steam);
    assert(sameLabel(L"Steam — синхронизация",L"Steam",Product::Steam,true));
    assert(!sameLabel(L"Steam — синхронизация",L"Steam",Product::Steam,false));
    assert(!sameLabel(L"Steam",L"SteamVR",Product::Steam,true));
    assert(sameLabel(L"Discord.exe",L"Discord",Product::Discord,true));
    assert(!sameLabel(L"Discord.exe",L"Discord Canary",Product::Discord,true));
    struct Record {std::wstring name,image;};
    std::vector<Record> statuses{{L"Connected",L"C:/App/Discord.exe"},{L"Steam.exe",L""}};
    assert(uniqueProduct(statuses,Product::Discord)==0 && uniqueProduct(statuses,Product::Steam)==1);
    statuses.push_back({L"Discord",L""});
    assert(uniqueProduct(statuses,Product::Discord)==-1);
    assert(product(L"SteamVR")==Product::Unknown);
    assert(product(L"fake Telegram.exe",true)==Product::Unknown);
    assert(uniqueProduct(app,Product::Steam)==-1 && uniqueProduct(app,Product::Telegram)==0);
    for(int n=0;n<1000;++n){
        int total=0;
        for(int p=0;p<pages(n);++p) {
            assert(count(n,p)<=capacity);
            if(n>0) assert(count(n,p)>0 && first(p)==total);
            total+=count(n,p);
        }
        assert(total==n);
    }
}
