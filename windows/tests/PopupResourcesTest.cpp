#include <windows.h>
#include <iostream>
#include <objbase.h>
bool ExerciseHiddenPopup();

int main() {
    if (FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED))) return 4;
    struct Cleanup { ~Cleanup(){ CoUninitialize(); } } cleanup;
    for(int i=0;i<4;++i) if(!ExerciseHiddenPopup()) return 1;
    GdiFlush();
    auto process=GetCurrentProcess();
    const auto gdi=GetGuiResources(process,GR_GDIOBJECTS);
    const auto user=GetGuiResources(process,GR_USEROBJECTS);
    for(int i=0;i<100;++i) if(!ExerciseHiddenPopup()) return 2;
    GdiFlush();
    const auto afterGdi=GetGuiResources(process,GR_GDIOBJECTS);
    const auto afterUser=GetGuiResources(process,GR_USEROBJECTS);
    std::cout<<"100 hidden menu cycles, GDI "<<gdi<<" -> "<<afterGdi
             <<", USER "<<user<<" -> "<<afterUser<<'\n';
    return afterGdi>gdi+3 || afterUser>user+3 ? 3 : 0;
}
