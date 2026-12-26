#include "platform/TrayRules.h"
#include <cassert>
struct Named {std::wstring name;};
int main(){
    using namespace tray;
    assert(clean(L"\n Telegram \r\n  Desktop  ")==L"Telegram Desktop");
    assert(clean(L" \t").empty());
    std::vector<Named> app{{L"Telegram"},{L"Steam"},{L"Steam"},{L"Steam Beta"}};
    assert(uniqueIndex(app,L"Steam")==-1);
    assert(uniqueIndex(app,L"Telegram")==0);
    assert(uniqueIndex(app,L"Steam Beta")==3);
    assert(uniqueIndex(app,L"")==-1 && uniqueIndex(app,L"Tele")==-1);
    for(int n=0;n<1000;++n){
        int total=std::min(n,pinned);
        for(int p=0;p<pages(n);++p) {
            assert(count(n,p)<=capacity);
            if(n>pinned) assert(count(n,p)>0 && first(p)==total);
            total+=count(n,p);
        }
        assert(total==n);
    }
}
