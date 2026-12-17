#include "ximage.h"

#include <gif_lib.h>
#include <imgui.h>
#include <theora/theora.h>

#include <cstdio>

bool layer2_image_codecs()
{
    ImGui::SetAllocatorFunctions(
        [](size_t size, void*) { return cxalloc(size); },
        [](void* ptr, void*) { cxfree(ptr); });
    auto* context = ImGui::CreateContext();
    const bool imgui = context && ImGui::GetCurrentContext() == context;
    ImGui::DestroyContext(context);

    theora_info info;
    theora_info_init(&info);
    const bool theora = theora_version_number() != 0 && info.width == 0;
    theora_info_clear(&info);

    CxImage input;
    if (!input.Create(8, 8, 24, CXIMAGE_FORMAT_JPG))
        return false;
    for (long y = 0; y < 8; ++y)
        for (long x = 0; x < 8; ++x)
            input.SetPixelColor(x, y, RGB(90, 120, 150));

    BYTE* buffer = nullptr;
    long size = 0;
    CxImage output;
    const bool encoded = input.Encode(buffer, size, CXIMAGE_FORMAT_JPG) && size > 0;
    const bool decoded = encoded && output.Decode(buffer, size, CXIMAGE_FORMAT_JPG);
    const bool jpeg = decoded && output.GetWidth() == 8 && output.GetHeight() == 8;
    if (!jpeg)
        std::fprintf(stderr, "JPEG failed (encoded=%d, decoded=%d, size=%ld, dimensions=%ux%u, error=%s)\n",
            encoded, decoded, size, output.GetWidth(), output.GetHeight(),
            encoded ? output.GetLastError() : input.GetLastError());
    input.FreeMemory(buffer);

    const bool gif = GifErrorString(D_GIF_ERR_NOT_GIF_FILE) != nullptr;
    if (!imgui || !theora || !gif)
        std::fprintf(stderr, "Library smoke failure (ImGui=%d, Theora=%d, GIF=%d)\n", imgui, theora, gif);
    return imgui && theora && jpeg && gif;
}
