#include "MediaService.h"
#include <windows.h>
#include <unknwn.h>
#include <objbase.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Storage.Streams.h>
#include <wincodec.h>
#include <shcore.h>
#include <wrl/client.h>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <utility>

namespace music {
namespace {
using namespace winrt::Windows::Media::Control;
using Manager=GlobalSystemMediaTransportControlsSessionManager;
using Session=GlobalSystemMediaTransportControlsSession;
using Status=GlobalSystemMediaTransportControlsSessionPlaybackStatus;
using Microsoft::WRL::ComPtr;
using namespace std::chrono_literals;

template<class Async> auto finish(Async operation) {
    if(operation.wait_for(2500ms)==winrt::Windows::Foundation::AsyncStatus::Started) {
        operation.Cancel();
        throw winrt::hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT));
    }
    return operation.GetResults();
}

std::shared_ptr<Cover> artwork(const winrt::Windows::Storage::Streams::IRandomAccessStreamReference& ref) {
    if(!ref) return {};
    auto bytes=finish(ref.OpenReadAsync());
    if(!bytes || bytes.Size()>16*1024*1024) return {};
    ComPtr<IStream> stream;
    winrt::check_hresult(CreateStreamOverRandomAccessStream(winrt::get_unknown(bytes),
        IID_PPV_ARGS(stream.GetAddressOf())));
    ComPtr<IWICImagingFactory> factory;
    winrt::check_hresult(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf())));
    ComPtr<IWICBitmapDecoder> decoder;
    winrt::check_hresult(factory->CreateDecoderFromStream(stream.Get(),nullptr,
        WICDecodeMetadataCacheOnDemand,decoder.GetAddressOf()));
    ComPtr<IWICBitmapFrameDecode> frame;
    winrt::check_hresult(decoder->GetFrame(0,frame.GetAddressOf()));
    UINT w{},h{};
    winrt::check_hresult(frame->GetSize(&w,&h));
    if(!w || !h || static_cast<uint64_t>(w)*h>32000000) return {};
    ComPtr<IWICBitmapScaler> scaler;
    winrt::check_hresult(factory->CreateBitmapScaler(scaler.GetAddressOf()));
    constexpr UINT n=Cover::side;
    winrt::check_hresult(scaler->Initialize(frame.Get(),n,n,WICBitmapInterpolationModeFant));
    ComPtr<IWICFormatConverter> converter;
    winrt::check_hresult(factory->CreateFormatConverter(converter.GetAddressOf()));
    winrt::check_hresult(converter->Initialize(scaler.Get(),GUID_WICPixelFormat32bppPBGRA,
        WICBitmapDitherTypeNone,nullptr,0,WICBitmapPaletteTypeCustom));
    auto result=std::make_shared<Cover>();
    result->pixels.resize(n*n*4);
    winrt::check_hresult(converter->CopyPixels(nullptr,n*4,n*n*4,result->pixels.data()));
    return result;
}

bool control(const Session& session, Command action) {
    if(!session) return false;
    switch(action) {
    case Command::Previous: return finish(session.TrySkipPreviousAsync());
    case Command::Next: return finish(session.TrySkipNextAsync());
    case Command::Toggle: {
        auto playback=session.GetPlaybackInfo();
        if(playback.Controls().IsPlayPauseToggleEnabled())
            return finish(session.TryTogglePlayPauseAsync());
        if(playback.PlaybackStatus()==Status::Playing) return finish(session.TryPauseAsync());
        return finish(session.TryPlayAsync());
    }
    default: return true;
    }
}

struct Reader {
    Manager manager{nullptr};
    Session selected{nullptr};
    std::wstring coverKey;
    std::shared_ptr<Cover> cover;

    void read(const Target& target, Snapshot& out) {
        if(!manager) manager=finish(Manager::RequestAsync());
        if(!manager) throw winrt::hresult_error(E_ACCESSDENIED);
        std::vector<Session> sessions;
        for(auto const& session:manager.GetSessions()) {
            try {
                std::wstring id=session.SourceAppUserModelId().c_str();
                auto info=session.GetPlaybackInfo();
                if(id.empty() || !info || info.PlaybackStatus()==Status::Closed) continue;
                out.sources.push_back({id,info.PlaybackStatus()==Status::Playing});
                sessions.push_back(session);
            } catch(const winrt::hresult_error&) {} // Session vanished during enumeration.
        }
        int index=selectSource(target,out.sources);
        if(index<0) { selected=nullptr; return; }
        selected=sessions[index];
        out.source=out.sources[index].id;
        auto info=selected.GetPlaybackInfo();
        if(!info) return;
        out.playing=info.PlaybackStatus()==Status::Playing;
        if(auto controls=info.Controls()) {
            out.previous=controls.IsPreviousEnabled();
            out.next=controls.IsNextEnabled();
            out.toggle=controls.IsPlayPauseToggleEnabled() ||
                (out.playing?controls.IsPauseEnabled():controls.IsPlayEnabled());
        }
        try {
            if(auto line=selected.GetTimelineProperties()) {
                const auto start=line.StartTime().count()/10000000;
                out.duration=line.EndTime().count()/10000000-start;
                out.position=line.Position().count()/10000000-start;
                if(out.playing && out.duration>0) {
                    auto age=std::chrono::duration_cast<std::chrono::seconds>(
                        winrt::clock::now()-line.LastUpdatedTime()).count();
                    if(age>0 && age<out.duration) out.position+=age;
                }
                out.sampledAt=GetTickCount64();
            }
        } catch(const winrt::hresult_error&) {}
        try {
            auto meta=finish(selected.TryGetMediaPropertiesAsync());
            if(!meta) return;
            out.title=meta.Title().c_str();
            out.artist=meta.Artist().c_str();
            auto key=out.source+L"\n"+out.artist+L"\n"+out.title;
            if(key!=coverKey || !cover) {
                cover.reset();
                coverKey=key;
                cover=artwork(meta.Thumbnail());
            }
            out.cover=cover;
        } catch(const winrt::hresult_error&) {} // Playback can work without metadata.
    }
};

// The worker owns all WinRT objects. Closing the popup invalidates pending
// results immediately, without joining a thread in the dock's mouse handler.
class Service {
    std::mutex mutex;
    std::condition_variable wake;
    Target target;
    std::shared_ptr<const Snapshot> snapshot;
    std::uint64_t generation{};
    Command pending=Command::None;
    bool active{},stopping{};
    std::thread worker;

    void loop() {
        Reader reader;
        std::uint64_t current=0;
        std::unique_lock lock(mutex);
        while(!stopping) {
            if(!active) {
                lock.unlock();
                reader=Reader{};
                lock.lock();
                wake.wait(lock,[&]{return active || stopping;});
                continue;
            }
            const auto request=target;
            const auto token=generation;
            auto action=std::exchange(pending,Command::None);
            lock.unlock();
            if(current!=token) { reader=Reader{}; current=token; }
            auto data=std::make_shared<Snapshot>();
            try {
                if(action!=Command::None && !control(reader.selected,action))
                    data->error=L"Плеер отклонил команду";
                reader.read(request,*data);
            } catch(...) {
                reader=Reader{};
                data->error=L"Нет доступа к плееру. Повторяем…";
            }
            lock.lock();
            if(token!=generation) continue;
            snapshot=std::move(data);
            wake.wait_for(lock,1500ms,[&]{return stopping || token!=generation || pending!=Command::None;});
        }
    }
public:
    Service():worker([this]{
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            loop();
            winrt::uninit_apartment();
        } catch(...) {
            auto data=std::make_shared<Snapshot>();
            data->error=L"Не удалось подключиться к Windows";
            std::lock_guard lock(mutex);
            snapshot=data;
        }
    }) {}
    ~Service() {
        { std::lock_guard lock(mutex); stopping=true; }
        wake.notify_one();
        worker.join();
    }
    void change(Target next,bool open) {
        std::lock_guard lock(mutex);
        target=std::move(next);
        ++generation;
        active=open;
        pending=Command::None;
        snapshot.reset();
        wake.notify_one();
    }
    void command(Command value) {
        std::lock_guard lock(mutex);
        if(active && snapshot && !snapshot->source.empty() && pending==Command::None) {
            pending=value;
            wake.notify_one();
        }
    }
    auto get() { std::lock_guard lock(mutex); return snapshot; }
};
Service& service() { static Service instance; return instance; }
}
void connect(Target target) { service().change(std::move(target),true); }
void disconnect() { service().change({},false); }
void send(Command action) { service().command(action); }
std::shared_ptr<const Snapshot> latest() { return service().get(); }
}
