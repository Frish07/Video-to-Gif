#include "media.hpp"
#include <mfapi.h>
#include <mferror.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <limits>

#ifdef __MINGW32__
// The import library exposes this SDK function, but some MinGW headers omit it.
extern "C" HRESULT WINAPI MFCreateMFByteStreamOnStream(IStream*, IMFByteStream**);
#endif

namespace loopcut {
void check(HRESULT hr, const wchar_t* operation) {
    if (SUCCEEDED(hr)) return;
    wchar_t code[20];
    swprintf_s(code, L" (0x%08X)", static_cast<unsigned>(hr));
    throw Error(std::wstring(operation) + code);
}

Video::Video(const std::wstring& path) {
    ComPtr<IMFAttributes> attributes;
    check(MFCreateAttributes(&attributes, 1), L"Создание декодера");
    check(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE), L"Подготовка декодера");
    if (path.empty()) {
        HMODULE module = GetModuleHandleW(nullptr);
        HRSRC resource = FindResourceW(module, MAKEINTRESOURCEW(101), RT_RCDATA);
        if (!resource) throw Error(L"Деморолик отсутствует.");
        const auto data = static_cast<const BYTE*>(LockResource(LoadResource(module, resource)));
        ComPtr<IStream> stream;
        stream.Attach(SHCreateMemStream(data, SizeofResource(module, resource)));
        if (!stream) throw std::bad_alloc();
        ComPtr<IMFByteStream> bytes;
        check(MFCreateMFByteStreamOnStream(stream.Get(), &bytes), L"Чтение деморолика");
        check(MFCreateSourceReaderFromByteStream(bytes.Get(), attributes.Get(), &reader), L"Открытие деморолика");
    } else {
        if (!std::filesystem::is_regular_file(path)) throw Error(L"Выберите существующий видеофайл.");
        check(MFCreateSourceReaderFromURL(path.c_str(), attributes.Get(), &reader), L"Windows не удалось открыть видео");
    }
    constexpr DWORD stream = MF_SOURCE_READER_FIRST_VIDEO_STREAM;
    check(reader->SetStreamSelection(MF_SOURCE_READER_ALL_STREAMS, FALSE), L"Выбор дорожки");
    check(reader->SetStreamSelection(stream, TRUE), L"В файле нет доступной видеодорожки");
    ComPtr<IMFMediaType> native, format;
    check(reader->GetNativeMediaType(stream, 0, &native), L"Чтение формата видео");
    native->GetUINT32(MF_MT_VIDEO_ROTATION, &rotation);
    check(MFCreateMediaType(&format), L"Создание формата");
    check(format->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video), L"Тип видеодорожки");
    check(format->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32), L"Формат кадра");
    check(reader->SetCurrentMediaType(stream, nullptr, format.Get()), L"Windows не удалось декодировать видео. Проверьте наличие кодека");
    readFormat();
    PROPVARIANT length{};
    check(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &length), L"Определение длительности");
    if (length.vt == VT_UI8 && length.uhVal.QuadPart <= static_cast<ULONGLONG>(LLONG_MAX))
        duration = static_cast<LONGLONG>(length.uhVal.QuadPart);
    PropVariantClear(&length);
    if (duration <= 0) throw Error(L"Длительность видео недоступна.");
}

void Video::readFormat() {
    ComPtr<IMFMediaType> format;
    check(reader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_VIDEO_STREAM, &format), L"Формат видео");
    UINT newWidth = 0, newHeight = 0;
    check(MFGetAttributeSize(format.Get(), MF_MT_FRAME_SIZE, &newWidth, &newHeight), L"Размер кадра");
    if (rawWidth && (newWidth != rawWidth || newHeight != rawHeight))
        throw Error(L"Размер кадра меняется внутри видео. Выберите файл с постоянным разрешением.");
    rawWidth = newWidth;
    rawHeight = newHeight;
    if (!rawWidth || !rawHeight || uint64_t(rawWidth) * rawHeight > 67108864) throw Error(L"Неподдерживаемый размер кадра.");
    UINT32 value;
    if (SUCCEEDED(format->GetUINT32(MF_MT_DEFAULT_STRIDE, &value))) stride = static_cast<LONG>(value);
    else check(MFGetStrideForBitmapInfoHeader(MFVideoFormat_RGB32.Data1, rawWidth, &stride), L"Шаг строк кадра");
    if (rotation != 90 && rotation != 180 && rotation != 270) rotation = 0;
    width = rotation % 180 ? rawHeight : rawWidth;
    height = rotation % 180 ? rawWidth : rawHeight;
}

void Video::readNext() {
    next.Reset();
    while (!next && !eof) {
        DWORD flags = 0;
        check(reader->ReadSample(MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, nullptr, &flags, &nextTime, &next), L"Ошибка декодирования кадра");
        if (flags & MF_SOURCE_READERF_ERROR) throw Error(L"Декодер сообщил об ошибке видео.");
        if (flags & MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) readFormat();
        eof = (flags & MF_SOURCE_READERF_ENDOFSTREAM) != 0;
    }
}

Frame Video::frameAt(LONGLONG time) {
    time = std::clamp(time, 0LL, duration - 1);
    if ((lastRequest >= 0 && time < lastRequest) || time - std::max(0LL, lastRequest) > second) {
        PROPVARIANT position{};
        position.vt = VT_I8;
        position.hVal.QuadPart = time;
        check(reader->SetCurrentPosition(GUID_NULL, position), L"Переход к кадру");
        current.Reset();
        next.Reset();
        eof = false;
    }
    lastRequest = time;
    if (!next && !eof) readNext();
    while (next && (!current || nextTime <= time)) {
        current = std::move(next);
        next.Reset();
        readNext();
    }
    if (!current) throw Error(L"В выбранном фрагменте нет доступных кадров.");
    return copyFrame(current.Get());
}

Frame Video::copyFrame(IMFSample* sample) {
    ComPtr<IMFMediaBuffer> buffer;
    check(sample->ConvertToContiguousBuffer(&buffer), L"Чтение кадра");
    Frame out{width, height, std::vector<BYTE>(size_t(width) * height * 4)};
    ComPtr<IMF2DBuffer> twoD;
    BYTE* row = nullptr;
    LONG pitch = stride;
    if (SUCCEEDED(buffer.As(&twoD))) {
        check(twoD->Lock2D(&row, &pitch), L"Доступ к строкам кадра");
        if (std::abs(static_cast<LONGLONG>(pitch)) < rawWidth * 4LL) {
            twoD->Unlock2D();
            throw Error(L"Повреждённая строка видеокадра.");
        }
    } else {
        DWORD length = 0;
        check(buffer->Lock(&row, nullptr, &length), L"Доступ к пикселям кадра");
        const auto offset = std::abs(static_cast<LONGLONG>(pitch)) * (rawHeight - 1);
        if (offset + rawWidth * 4 > length) {
            buffer->Unlock();
            throw Error(L"Повреждённый буфер видеокадра.");
        }
        if (pitch < 0) row += offset;
    }
    for (UINT y = 0; y < rawHeight; ++y) {
        const BYTE* src = row + ptrdiff_t(y) * pitch;
        if (rotation == 0) {
            memcpy(out.pixels.data() + size_t(y) * width * 4, src, rawWidth * 4);
        } else {
            for (UINT x = 0; x < rawWidth; ++x) {
                UINT dx = rawWidth - 1 - x, dy = rawHeight - 1 - y;
                if (rotation == 90) { dx = rawHeight - 1 - y; dy = x; }
                if (rotation == 270) { dx = y; dy = rawWidth - 1 - x; }
                memcpy(out.pixels.data() + (size_t(dy) * width + dx) * 4, src + x * 4, 4);
            }
        }
    }
    if (twoD) twoD->Unlock2D(); else buffer->Unlock();
    return out;
}

SIZE outputSize(UINT w, UINT h, UINT limit) {
    const double scale = std::min({1., double(limit) / w, 1440. / h});
    return {std::max(1L, std::lround(w * scale)), std::max(1L, std::lround(h * scale))};
}

class GifWriter {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapEncoder> encoder;
public:
    GifWriter(const wchar_t* path, bool loop) {
        check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), L"Кодировщик изображений");
        check(factory->CreateStream(&stream), L"Создание потока GIF");
        check(stream->InitializeFromFilename(path, GENERIC_WRITE), L"Открытие выходного файла");
        check(factory->CreateEncoder(GUID_ContainerFormatGif, nullptr, &encoder), L"Создание GIF");
        check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), L"Подготовка GIF");
        if (loop) {
            ComPtr<IWICMetadataQueryWriter> metadata;
            check(encoder->GetMetadataQueryWriter(&metadata), L"Метаданные GIF");
            BYTE app[] = "NETSCAPE2.0";
            BYTE repeat[] = {3, 1, 0, 0};
            PROPVARIANT value{};
            value.vt = VT_VECTOR | VT_UI1;
            value.caub = {11, app};
            check(metadata->SetMetadataByName(L"/appext/Application", &value), L"Повтор GIF");
            value.caub = {sizeof(repeat), repeat};
            check(metadata->SetMetadataByName(L"/appext/Data", &value), L"Число повторов GIF");
        }
    }
    void add(Frame& input, SIZE size, UINT colors, USHORT delay) {
        ComPtr<IWICBitmap> bitmap;
        check(factory->CreateBitmapFromMemory(input.width, input.height, GUID_WICPixelFormat32bppBGR, input.width * 4,
              static_cast<UINT>(input.pixels.size()), input.pixels.data(), &bitmap), L"Подготовка изображения");
        ComPtr<IWICBitmapScaler> scaler;
        check(factory->CreateBitmapScaler(&scaler), L"Создание масштабирования");
        check(scaler->Initialize(bitmap.Get(), size.cx, size.cy, WICBitmapInterpolationModeFant), L"Масштабирование кадра");
        ComPtr<IWICPalette> palette;
        check(factory->CreatePalette(&palette), L"Создание палитры");
        check(palette->InitializeFromBitmap(scaler.Get(), colors, FALSE), L"Вычисление палитры");
        ComPtr<IWICFormatConverter> indexed;
        check(factory->CreateFormatConverter(&indexed), L"Создание преобразователя");
        check(indexed->Initialize(scaler.Get(), GUID_WICPixelFormat8bppIndexed, WICBitmapDitherTypeErrorDiffusion,
              palette.Get(), 0, WICBitmapPaletteTypeCustom), L"Преобразование цветов");
        ComPtr<IWICBitmapFrameEncode> frame;
        check(encoder->CreateNewFrame(&frame, nullptr), L"Новый кадр GIF");
        check(frame->Initialize(nullptr), L"Подготовка кадра GIF");
        check(frame->SetSize(size.cx, size.cy), L"Размер GIF");
        WICPixelFormatGUID format = GUID_WICPixelFormat8bppIndexed;
        check(frame->SetPixelFormat(&format), L"Цветовой формат GIF");
        check(frame->SetPalette(palette.Get()), L"Палитра GIF");
        ComPtr<IWICMetadataQueryWriter> metadata;
        check(frame->GetMetadataQueryWriter(&metadata), L"Метаданные кадра");
        PROPVARIANT value{};
        value.vt = VT_UI2;
        value.uiVal = delay;
        check(metadata->SetMetadataByName(L"/grctlext/Delay", &value), L"Длительность кадра");
        check(frame->WriteSource(indexed.Get(), nullptr), L"Запись пикселей GIF");
        check(frame->Commit(), L"Сохранение кадра");
        STATSTG info{};
        check(stream->Stat(&info, STATFLAG_NONAME), L"Размер файла");
        if (info.cbSize.QuadPart > 100ULL * 1024 * 1024) throw Error(L"GIF превысил 100 МБ. Сократите фрагмент или уменьшите ширину.");
    }
    void finish() { check(encoder->Commit(), L"Завершение записи GIF"); }
};

bool exportGif(const std::wstring& input, const std::wstring& output, const Settings& s,
               const std::atomic_bool& cancelled, const std::function<void(int)>& progress) {
    Video video(input);
    if (s.start < 0 || s.end <= s.start || s.end > video.duration || s.fps == 0 || s.fps > 50 ||
        s.width == 0 || s.colors < 2 || s.colors > 256) throw Error(L"Проверьте границы фрагмента и настройки GIF.");
    const SIZE size = outputSize(video.width, video.height, s.width);
    const LONGLONG length = s.end - s.start;
    const LONGLONG frames = static_cast<LONGLONG>(std::ceil(static_cast<long double>(length) * s.fps / second));
    const LONGLONG ticks = std::max(frames, (length + 50000) / 100000);
    const auto directory = std::filesystem::absolute(output).parent_path();
    if (!input.empty() && std::filesystem::exists(output) && std::filesystem::equivalent(input, output))
        throw Error(L"Выберите имя, отличное от исходного видео.");
    wchar_t temporary[MAX_PATH]{};
    if (!GetTempFileNameW(directory.c_str(), L"lpc", 0, temporary)) throw Error(L"Не удалось создать временный файл рядом с GIF.");
    struct Cleanup { const wchar_t* path; ~Cleanup() { DeleteFileW(path); } } cleanup{temporary};
    {
        GifWriter writer(temporary, s.loop);
        LONGLONG previous = 0;
        for (LONGLONG i = 0; i < frames; ++i) {
            if (cancelled.load()) return false;
            Frame image = video.frameAt(s.start + i * second / s.fps);
            const auto tick = std::clamp(((i + 1) * 100 + s.fps / 2) / s.fps, previous + 1, ticks - (frames - i - 1));
            writer.add(image, size, s.colors, static_cast<USHORT>(tick - previous));
            previous = tick;
            progress(static_cast<int>((i + 1) * 100 / frames));
        }
        writer.finish();
    }
    if (cancelled.load()) return false;
    if (!MoveFileExW(temporary, output.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
        throw Error(L"Не удалось сохранить GIF. Убедитесь, что файл доступен для записи.");
    return true;
}
}
