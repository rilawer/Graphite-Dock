#pragma once
#include <windows.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#include <endpointvolume.h>
#include <wrl/client.h>
#include <wininet.h>
#include <string>
#include <memory>
#include <atomic>
namespace tray {
constexpr int sound=-6,network=-7,language=-8,calendar=-9,microphone=-10;
struct Status {
    std::wstring time,date,lang;
    bool mic{},online{},mute{};
    int volume=-1;
    bool operator==(const Status&) const=default;
    void read() {
        wchar_t buf[80]{};
        SYSTEMTIME now{};
        GetLocalTime(&now);
        if(GetTimeFormatW(LOCALE_USER_DEFAULT,TIME_NOSECONDS,&now,nullptr,buf,80)) time=buf;
        if(GetDateFormatW(LOCALE_USER_DEFAULT,0,&now,L"dd.MM.yyyy",buf,80)) date=buf;
        auto id=GetWindowThreadProcessId(GetForegroundWindow(),nullptr);
        auto hkl=GetKeyboardLayout(id);
        if(GetLocaleInfoW(LOWORD(reinterpret_cast<ULONG_PTR>(hkl)),LOCALE_SISO639LANGNAME,buf,80)){
            CharUpperBuffW(buf,lstrlenW(buf));lang=buf;
        }
    }
    void devices() {
        using Microsoft::WRL::ComPtr;
        DWORD flags{};
        online=InternetGetConnectedState(&flags,0)!=FALSE;
        mic=false;volume=-1;mute=false;
        ComPtr<IMMDeviceEnumerator> devices;
        if(FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&devices)))) return;
        ComPtr<IMMDevice> out;
        ComPtr<IAudioEndpointVolume> master;
        if(SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&out)) &&
           SUCCEEDED(out->Activate(__uuidof(IAudioEndpointVolume),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(master.GetAddressOf())))){
            float level{}; BOOL muted{};
            if(SUCCEEDED(master->GetMasterVolumeLevelScalar(&level))) volume=int(level*100+.5f);
            if(SUCCEEDED(master->GetMute(&muted))) mute=muted!=FALSE;
        }
        ComPtr<IMMDeviceCollection> inputs;
        if(FAILED(devices->EnumAudioEndpoints(eCapture,DEVICE_STATE_ACTIVE,&inputs))) return;
        UINT n{};
        inputs->GetCount(&n);
        for(UINT i=0;i<n;++i){
            ComPtr<IMMDevice> device;
            ComPtr<IAudioSessionManager2> manager;
            ComPtr<IAudioSessionEnumerator> sessions;
            if(FAILED(inputs->Item(i,&device)) ||
               FAILED(device->Activate(__uuidof(IAudioSessionManager2),CLSCTX_ALL,nullptr,reinterpret_cast<void**>(manager.GetAddressOf()))) ||
               FAILED(manager->GetSessionEnumerator(&sessions))) continue;
            int total{};
            sessions->GetCount(&total);
            for(int j=0;j<total;++j){
                ComPtr<IAudioSessionControl> control;
                AudioSessionState state{};
                if(SUCCEEDED(sessions->GetSession(j,&control)) && SUCCEEDED(control->GetState(&state)) &&
                   state==AudioSessionStateActive){mic=true;return;}
            }
        }
    }
};
// Audio endpoints can take time to respond when devices disconnect.
struct DeviceTask {
    Status data;
    std::atomic<bool> ready{};
    static void CALLBACK probe(PTP_CALLBACK_INSTANCE,void* context) {
        std::unique_ptr<std::shared_ptr<DeviceTask>> holder(static_cast<std::shared_ptr<DeviceTask>*>(context));
        if(SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
            (**holder).data.devices();
            CoUninitialize();
        }
        (**holder).ready=true;
    }
    static std::shared_ptr<DeviceTask> begin() {
        auto result=std::make_shared<DeviceTask>();
        auto holder=new std::shared_ptr<DeviceTask>(result);
        if(!TrySubmitThreadpoolCallback(probe,holder,nullptr)) {delete holder;return {};}
        return result;
    }
};
inline void shortcut(WORD key,bool win=true) {
    INPUT keys[4]{};
    int n=0;
    auto add=[&](WORD vk,DWORD flags){
        auto& i=keys[n++];
        i.type=INPUT_KEYBOARD;i.ki.wVk=vk;i.ki.dwFlags=flags;
    };
    if(win) add(VK_LWIN,KEYEVENTF_EXTENDEDKEY);
    add(key,0);add(key,KEYEVENTF_KEYUP);
    if(win) add(VK_LWIN,KEYEVENTF_EXTENDEDKEY|KEYEVENTF_KEYUP);
    SendInput(n,keys,sizeof(INPUT));
}
inline void systemClick(int key,bool right) {
    if(right || key==microphone) {
        auto uri=key==sound?L"ms-settings:sound":key==network?L"ms-settings:network-status":
            key==microphone?L"ms-settings:privacy-microphone":key==language?L"ms-settings:regionlanguage":L"ms-settings:dateandtime";
        ShellExecuteW(nullptr,L"open",uri,nullptr,nullptr,SW_SHOW);
    } else shortcut(key==calendar?'N':key==language?VK_SPACE:'A');
}
}
