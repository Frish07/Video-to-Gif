#pragma once
#include <windows.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <atomic>
#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace loopcut {
using Microsoft::WRL::ComPtr;
constexpr LONGLONG second = 10000000;

struct Error : std::runtime_error {
    std::wstring message;
    explicit Error(std::wstring text) : std::runtime_error("Loopcut"), message(std::move(text)) {}
};
void check(HRESULT result, const wchar_t* operation);

struct Frame {
    UINT width = 0, height = 0;
    std::vector<BYTE> pixels; // top-down 32-bit BGR
};

class Video {
public:
    explicit Video(const std::wstring& path); // Empty path opens the bundled demo.
    Frame frameAt(LONGLONG time);
    LONGLONG duration = 0;
    UINT width = 0, height = 0;
private:
    ComPtr<IMFSourceReader> reader;
    ComPtr<IMFSample> current, next;
    LONGLONG nextTime = 0, lastRequest = -1;
    UINT rawWidth = 0, rawHeight = 0, rotation = 0;
    LONG stride = 0;
    bool eof = false;
    void readFormat();
    void readNext();
    Frame copyFrame(IMFSample* sample);
};

struct Settings {
    LONGLONG start = 0, end = 0;
    UINT width = 640, fps = 15, colors = 256;
    bool loop = true;
};
SIZE outputSize(UINT width, UINT height, UINT limit);
// Returns false on cancellation. The destination is replaced only on success.
bool exportGif(const std::wstring& input, const std::wstring& output, const Settings& settings,
               const std::atomic_bool& cancelled, const std::function<void(int)>& progress);
}
