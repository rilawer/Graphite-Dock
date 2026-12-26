#include "ui/PanelRules.h"
#include <cassert>
#include <climits>
int main() {
    using namespace panels;
    for(auto& a:controls) {
        assert(a.x>=0 && a.y>=0 && a.w>0 && a.h>0 && a.x+a.w<=width && a.y+a.h<=height);
        for(auto& b:controls) if(&a!=&b)
            assert(a.x+a.w<=b.x || b.x+b.w<=a.x || a.y+a.h<=b.y || b.y+b.h<=a.y);
    }
    assert(elapsed(4,100,true,500,3500)==7);
    assert(elapsed(4,100,false,500,3500)==4);
    assert(elapsed(4,100,true,500,300)==4);
    assert(elapsed(-1,100,true,0,3500)==0);
    assert(elapsed(5,0,true,500,3500)==0);
    assert(elapsed(LLONG_MAX,100,true,1,5000)==100);
    assert(offset(100,50,5,12,0,200)==88);
    assert(offset(100,50,185,12,0,200)==112);
    assert(offset(-20,10,-100,12,-25,0)==-25);
    for(int i=-1;i<30;++i) for(int j=-1;j<30;++j)
        assert(accept(i,j)==(i==j && i!=-1));
}
