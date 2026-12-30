#include "probe.h"
#include "util.h"
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>
#include <wrl/client.h>
#include <future>
#include <memory>
#include <thread>
using Microsoft::WRL::ComPtr;

static int viaMediaFoundation(const std::wstring& target) {
    // On its own thread, so an unresponsive network drive cannot hang the app.
    auto p = std::make_shared<std::promise<int>>();
    auto f = p->get_future();
    std::thread([p, target] {
        int secs = 0;
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
            {
                ComPtr<IMFSourceReader> r;
                PROPVARIANT v;
                PropVariantInit(&v);
                if (SUCCEEDED(MFCreateSourceReaderFromURL(target.c_str(), nullptr, &r)) &&
                    SUCCEEDED(r->GetPresentationAttribute((DWORD)MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &v))) {
                    ULONGLONG t = 0;
                    if (SUCCEEDED(PropVariantToUInt64(v, &t))) secs = (int)(t / 10000000);
                }
                PropVariantClear(&v);
            }
            MFShutdown();
        }
        CoUninitialize();
        p->set_value(secs);
    }).detach();
    return f.wait_for(std::chrono::seconds(8)) == std::future_status::ready ? f.get() : 0;
}

static std::wstring findFfprobe() {
    std::wstring beside = exeDir() + L"\\ffprobe.exe";
    if (GetFileAttributesW(beside.c_str()) != INVALID_FILE_ATTRIBUTES) return beside;
    if (GetFileAttributesW(L"C:\\ffmpeg\\bin\\ffprobe.exe") != INVALID_FILE_ATTRIBUTES) return L"C:\\ffmpeg\\bin\\ffprobe.exe";
    return {};
}

static int viaFfprobe(const std::wstring& target) {
    std::wstring exe = findFfprobe();
    if (exe.empty() || target.find(L'"') != std::wstring::npos) return 0;
    SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return 0;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    PROCESS_INFORMATION pi{};
    std::wstring cmd = L"\"" + exe + L"\" -v error -show_entries format=duration -of default=noprint_wrappers=1:nokey=1 \"" + target + L"\"";
    int secs = 0;
    BOOL ok = CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (ok) {
        if (WaitForSingleObject(pi.hProcess, 8000) == WAIT_OBJECT_0) {
            char b[64] = {};
            DWORD n = 0;
            if (ReadFile(rd, b, sizeof b - 1, &n, nullptr)) secs = (int)atof(b);
        } else TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    CloseHandle(rd);
    return std::max(0, secs);
}

int probeDuration(const std::wstring& target) {
    int s = isUrl(target) ? viaFfprobe(target) : viaMediaFoundation(target);
    return s ? s : isUrl(target) ? viaMediaFoundation(target) : viaFfprobe(target);
}
