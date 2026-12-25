// Pictures through the Windows Imaging Component (see image_import.hpp).
#include "image_import.hpp"

#include <fuail/core/paths.hpp>

#include <algorithm>
#include <cmath>
#include <windows.h>
// After windows.h, which they need.
#include <propvarutil.h>
#include <wincodec.h>
#include <wrl/client.h>

namespace fuail::app {

namespace {

using Microsoft::WRL::ComPtr;

// The resolution written by programs that do not know one.
constexpr double largest_empty_dpi = 96.0;

// The turn a camera notes in a JPEG or TIFF, so that the picture shows as it was taken.
WICBitmapTransformOptions noted_turn(IWICBitmapFrameDecode& frame) {
    ComPtr<IWICMetadataQueryReader> notes;
    PROPVARIANT value;
    PropVariantInit(&value);
    USHORT orientation = 1;
    if (SUCCEEDED(frame.GetMetadataQueryReader(&notes)) &&
        SUCCEEDED(notes->GetMetadataByName(L"System.Photo.Orientation", &value)) &&
        value.vt == VT_UI2) {
        orientation = value.uiVal;
    }
    PropVariantClear(&value);
    switch (orientation) {
    case 3:
        return WICBitmapTransformRotate180;
    case 6:
        return WICBitmapTransformRotate90;
    case 8:
        return WICBitmapTransformRotate270;
    default:
        return WICBitmapTransformRotate0;
    }
}

std::optional<Picture> decode(IWICImagingFactory& factory, IWICBitmapDecoder& decoder) {
    ComPtr<IWICBitmapFrameDecode> frame;
    UINT width = 0;
    UINT height = 0;
    if (FAILED(decoder.GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        width == 0 || height == 0) {
        return std::nullopt;
    }
    Picture picture{.image = {}, .width_in_file = width, .dots_per_inch = {}};
    double across = 0.0;
    double down = 0.0;
    if (SUCCEEDED(frame->GetResolution(&across, &down)) && std::abs(across - down) < 1.0 &&
        across > largest_empty_dpi + 0.5) {
        picture.dots_per_inch = across;
    }
    ComPtr<IWICBitmapSource> source = frame;
    if (const UINT longest = std::max(width, height); longest > max_picture_side) {
        const double factor = static_cast<double>(max_picture_side) / longest;
        const auto scaled = [factor](UINT side) {
            return std::max(1U, static_cast<UINT>(std::lround(side * factor)));
        };
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory.CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(), scaled(width), scaled(height),
                                      WICBitmapInterpolationModeFant))) {
            return std::nullopt;
        }
        source = scaler;
    }
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory.CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(source.Get(), GUID_WICPixelFormat32bppRGBA,
                                     WICBitmapDitherTypeNone, nullptr, 0.0,
                                     WICBitmapPaletteTypeCustom))) {
        return std::nullopt;
    }
    source = converter;
    if (const WICBitmapTransformOptions turn = noted_turn(*frame.Get());
        turn != WICBitmapTransformRotate0) {
        // Turning reads the pixels in no particular order, so they are decoded first.
        ComPtr<IWICBitmap> decoded;
        ComPtr<IWICBitmapFlipRotator> rotator;
        if (FAILED(factory.CreateBitmapFromSource(source.Get(), WICBitmapCacheOnLoad, &decoded)) ||
            FAILED(factory.CreateBitmapFlipRotator(&rotator)) ||
            FAILED(rotator->Initialize(decoded.Get(), turn))) {
            return std::nullopt;
        }
        source = rotator;
        if (turn != WICBitmapTransformRotate180) {
            picture.width_in_file = height;
        }
    }
    if (FAILED(source->GetSize(&width, &height))) {
        return std::nullopt;
    }
    Image& image = picture.image;
    image.width = width;
    image.height = height;
    const UINT row = width * 4;
    image.rgba.resize(static_cast<std::size_t>(row) * height);
    if (FAILED(source->CopyPixels(nullptr, row, static_cast<UINT>(image.rgba.size()),
                                  image.rgba.data()))) {
        return std::nullopt;
    }
    return picture;
}

std::optional<Picture> decode_file(const std::string& path, bool& opened) {
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromFilename(to_path(path).c_str(), GENERIC_READ))) {
        return std::nullopt;
    }
    opened = true;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr,
                                                WICDecodeMetadataCacheOnDemand, &decoder))) {
        return std::nullopt;
    }
    return decode(*factory.Get(), *decoder.Get());
}

} // namespace

std::vector<std::string> picture_extensions() {
    return {"png", "jpg", "jpeg", "tif", "tiff", "bmp", "webp"};
}

std::optional<Picture> read_picture(const std::string& path, Message& error) {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool opened = false;
    std::optional<Picture> picture = decode_file(path, opened);
    if (SUCCEEDED(com)) {
        CoUninitialize();
    }
    if (!picture) {
        error = {opened ? "app.fabric.look.error.picture" : "app.file.error.read",
                 {{"path", path}}};
    }
    return picture;
}

} // namespace fuail::app
