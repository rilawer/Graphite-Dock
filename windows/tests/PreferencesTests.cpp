#include "ui/Preferences.h"
#include <cassert>
#include <cmath>

int main() {
    using namespace prefs;
    for(int mode=0;mode<3;++mode)
        for(int accent=0;accent<accentCount;++accent)
            for(bool animate:{true,false}) {
                const Choice value{mode,accent,animate};
                assert(decode(encode(value))==value);
            }
    for(auto line:{"","ui2 1 4 0","ui1 -1 4 0","ui1 3 2 0","ui1 2 6 1",
                   "ui1 1 -1 0","ui1 1 1 2","ui1 2 1 0 unexpected","ui1 2 1"})
        assert(decode(line)==Choice{});
    for(int row=0;row<pageCount;++row) {
        const auto page=order[row];
        assert(rowOf(page)==row);
        assert(next(page,1)==order[(row+1)%pageCount]);
        assert(next(page,-1)==order[(row+pageCount-1)%pageCount]);
        for(float scale:{.5f,.65f,.75f,1.f,1.25f,1.5f,1.75f,2.f}) {
            auto px=[scale](int i){return std::lround(scale*i);};
            assert(px(navY(row)+navHeight)<=px(row==pageCount-1?610:navY(row+1)));
        }
    }
    assert(next(5,1)==12 && next(12,1)==6);
    for(int row:{6,11}) assert(navY(row)-navY(row-1)-navHeight>=34);
    assert(bodyY(193+7*38)+36<595 && bodyY(457)+36<595);
    assert(next(2,1)==11 && next(11,1)==3);
    assert(bodyX(250)==272 && bodyX(834)==908);
    assert(bodyY(460)+36<595 && appearanceY(115)>225);
    assert(appearanceY(460)+36<595 && appearanceY(461)==appearanceY(460));
    assert(ease(-1)==0 && ease(1)==1 && ease(2)==1);
    for(int i=1;i<=100;++i) assert(ease(i*.01f)>=ease((i-1)*.01f));
}
