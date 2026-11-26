#include <d3d11.h>
#include <dwmapi.h>
#include <filesystem>
#include <vector>
#include <wincodec.h>
#include <windows.h>

#include "gui/app.hpp"
#include "gui/platform.hpp"
#include "imgui.h"
#include "imgui_impl_dx11.h"
#include "imgui_impl_win32.h"

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

static ID3D11Device* g_device = nullptr;
static ID3D11DeviceContext* g_context = nullptr;
static IDXGISwapChain* g_swapChain = nullptr;
static ID3D11RenderTargetView* g_rtv = nullptr;
static UINT g_resizeW = 0, g_resizeH = 0;
static bool g_occluded = false;
static gui::App* g_app = nullptr;
static HCURSOR g_cursor = nullptr;

static bool save_backbuffer_png(ID3D11Device* dev, ID3D11DeviceContext* ctx, IDXGISwapChain* swap, const wchar_t* path) {
    ID3D11Texture2D* back = nullptr;
    if (FAILED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) return false;
    D3D11_TEXTURE2D_DESC desc;
    back->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;
    ID3D11Texture2D* staging = nullptr;
    if (FAILED(dev->CreateTexture2D(&desc, nullptr, &staging))) {
        back->Release();
        return false;
    }
    ctx->CopyResource(staging, back);
    back->Release();

    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
        staging->Release();
        return false;
    }

    IWICImagingFactory* wic = nullptr;
    IWICBitmapEncoder* enc = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IWICStream* stream = nullptr;
    bool ok = false;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic)))) {
        if (SUCCEEDED(wic->CreateStream(&stream))) {
            if (SUCCEEDED(stream->InitializeFromFilename(path, GENERIC_WRITE))) {
                if (SUCCEEDED(wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &enc))) {
                    enc->Initialize(stream, WICBitmapEncoderNoCache);
                    enc->CreateNewFrame(&frame, nullptr);
                    frame->Initialize(nullptr);
                    frame->SetSize(desc.Width, desc.Height);
                    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
                    frame->SetPixelFormat(&format);
                    std::vector<uint8_t> pixels(static_cast<size_t>(desc.Width) * desc.Height * 4);
                    const uint8_t* src = static_cast<const uint8_t*>(mapped.pData);
                    for (UINT y = 0; y < desc.Height; ++y) {
                        const uint8_t* srow = src + y * mapped.RowPitch;
                        uint8_t* drow = &pixels[static_cast<size_t>(y) * desc.Width * 4];
                        for (UINT x = 0; x < desc.Width; ++x) {
                            drow[x * 4 + 0] = srow[x * 4 + 2];
                            drow[x * 4 + 1] = srow[x * 4 + 1];
                            drow[x * 4 + 2] = srow[x * 4 + 0];
                            drow[x * 4 + 3] = srow[x * 4 + 3];
                        }
                    }
                    frame->WritePixels(desc.Height, desc.Width * 4, static_cast<UINT>(pixels.size()), pixels.data());
                    frame->Commit();
                    enc->Commit();
                    ok = true;
                }
            }
        }
    }
    if (frame) frame->Release();
    if (enc) enc->Release();
    if (stream) stream->Release();
    if (wic) wic->Release();
    ctx->Unmap(staging, 0);
    staging->Release();
    return ok;
}

static ID3D11ShaderResourceView* load_png_resource(int id, ImVec2& size) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!res) return nullptr;
    HGLOBAL mem = LoadResource(nullptr, res);
    const DWORD bytes = SizeofResource(nullptr, res);
    if (!mem || !bytes) return nullptr;
    IWICImagingFactory* wic = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICFormatConverter* conv = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    UINT w = 0, h = 0;
    if (SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory(static_cast<BYTE*>(LockResource(mem)), bytes)) &&
        SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(frame, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(conv->GetSize(&w, &h))) {
        std::vector<uint8_t> px(static_cast<size_t>(w) * h * 4);
        if (SUCCEEDED(conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(px.size()), px.data()))) {
            D3D11_TEXTURE2D_DESC td{};
            td.Width = w; td.Height = h; td.MipLevels = 1; td.ArraySize = 1;
            td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1;
            td.Usage = D3D11_USAGE_IMMUTABLE; td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SUBRESOURCE_DATA init{px.data(), w * 4, 0};
            ID3D11Texture2D* tex = nullptr;
            if (SUCCEEDED(g_device->CreateTexture2D(&td, &init, &tex))) {
                g_device->CreateShaderResourceView(tex, nullptr, &srv);
                tex->Release();
                size = ImVec2(static_cast<float>(w), static_cast<float>(h));
            }
        }
    }
    if (conv) conv->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (stream) stream->Release();
    if (wic) wic->Release();
    return srv;
}

static HCURSOR load_cursor_resource(int id, int size, float hotX, float hotY) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    if (!res) return nullptr;
    HGLOBAL mem = LoadResource(nullptr, res);
    const DWORD bytes = SizeofResource(nullptr, res);
    if (!mem || !bytes) return nullptr;
    IWICImagingFactory* wic = nullptr;
    IWICStream* stream = nullptr;
    IWICBitmapDecoder* dec = nullptr;
    IWICBitmapFrameDecode* frame = nullptr;
    IWICBitmapScaler* scaler = nullptr;
    IWICFormatConverter* conv = nullptr;
    HCURSOR cur = nullptr;
    void* bits = nullptr;
    BITMAPV5HEADER bh{};
    bh.bV5Size = sizeof(bh);
    bh.bV5Width = size;
    bh.bV5Height = -size;
    bh.bV5Planes = 1;
    bh.bV5BitCount = 32;
    bh.bV5Compression = BI_BITFIELDS;
    bh.bV5RedMask = 0x00FF0000;
    bh.bV5GreenMask = 0x0000FF00;
    bh.bV5BlueMask = 0x000000FF;
    bh.bV5AlphaMask = 0xFF000000;
    HDC dc = GetDC(nullptr);
    HBITMAP color = CreateDIBSection(dc, reinterpret_cast<BITMAPINFO*>(&bh), DIB_RGB_COLORS, &bits, nullptr, 0);
    ReleaseDC(nullptr, dc);
    HBITMAP mask = CreateBitmap(size, size, 1, 1, nullptr);
    if (color && mask &&
        SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) &&
        SUCCEEDED(wic->CreateStream(&stream)) &&
        SUCCEEDED(stream->InitializeFromMemory(static_cast<BYTE*>(LockResource(mem)), bytes)) &&
        SUCCEEDED(wic->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnLoad, &dec)) &&
        SUCCEEDED(dec->GetFrame(0, &frame)) && SUCCEEDED(wic->CreateBitmapScaler(&scaler)) &&
        SUCCEEDED(scaler->Initialize(frame, size, size, WICBitmapInterpolationModeHighQualityCubic)) &&
        SUCCEEDED(wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(scaler, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0,
                                   WICBitmapPaletteTypeCustom)) &&
        SUCCEEDED(conv->CopyPixels(nullptr, size * 4, size * size * 4, static_cast<BYTE*>(bits)))) {
        ICONINFO ii{};
        ii.fIcon = FALSE;
        ii.xHotspot = static_cast<DWORD>(hotX * size);
        ii.yHotspot = static_cast<DWORD>(hotY * size);
        ii.hbmMask = mask;
        ii.hbmColor = color;
        cur = CreateIconIndirect(&ii);
    }
    if (conv) conv->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
    if (dec) dec->Release();
    if (stream) stream->Release();
    if (wic) wic->Release();
    if (color) DeleteObject(color);
    if (mask) DeleteObject(mask);
    return cur;
}

static ImFont* load_menu_font(ImGuiIO& io, float px) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10));
    if (!res) return nullptr;
    HGLOBAL mem = LoadResource(nullptr, res);
    const DWORD size = SizeofResource(nullptr, res);
    if (!mem || !size) return nullptr;
    void* copy = IM_ALLOC(size);
    memcpy(copy, LockResource(mem), size);
    return io.Fonts->AddFontFromMemoryTTF(copy, static_cast<int>(size), px);
}

static void create_rtv() {
    ID3D11Texture2D* back = nullptr;
    g_swapChain->GetBuffer(0, IID_PPV_ARGS(&back));
    g_device->CreateRenderTargetView(back, nullptr, &g_rtv);
    back->Release();
}
static void release_rtv() {
    if (g_rtv) { g_rtv->Release(); g_rtv = nullptr; }
}

static bool create_device(HWND hwnd) {
    DXGI_SWAP_CHAIN_DESC sd{};
    sd.BufferCount = 2;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL got;
    HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, levels, 2,
                                               D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    if (hr == DXGI_ERROR_UNSUPPORTED)
        hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, levels, 2,
                                           D3D11_SDK_VERSION, &sd, &g_swapChain, &g_device, &got, &g_context);
    if (FAILED(hr)) return false;
    create_rtv();
    return true;
}

static void destroy_device() {
    release_rtv();
    if (g_swapChain) g_swapChain->Release();
    if (g_context) g_context->Release();
    if (g_device) g_device->Release();
}

static LRESULT WINAPI wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wp, lp)) return 1;
    switch (msg) {
    case WM_SIZE:
        if (wp != SIZE_MINIMIZED) { g_resizeW = LOWORD(lp); g_resizeH = HIWORD(lp); }
        return 0;
    case WM_CLOSE:
        if (g_app && g_app->installing()) {
            MessageBoxW(hwnd, L"The converted files are being copied into the game folder. Please wait a moment.",
                        L"Installing", MB_OK | MB_ICONINFORMATION);
            return 0;
        }
        if (g_app && g_app->busy() &&
            MessageBoxW(hwnd, L"The conversion is still running. Quit anyway?\n\nNothing in the game folder has been changed yet.",
                        L"Quit", MB_YESNO | MB_ICONQUESTION) != IDYES)
            return 0;
        if (g_app && g_app->busy()) ExitProcess(1);
        DestroyWindow(hwnd);
        return 0;
    case WM_SETCURSOR:
        if (g_cursor && LOWORD(lp) == HTCLIENT) { SetCursor(g_cursor); return TRUE; }
        break;
    case WM_SYSCOMMAND:
        if ((wp & 0xfff0) == SC_KEYMENU) return 0;
        break;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    ImGui_ImplWin32_EnableDpiAwareness();

    WNDCLASSEXW wc{sizeof(wc), CS_CLASSDC, wnd_proc, 0, 0, inst, LoadIconW(inst, MAKEINTRESOURCEW(1)),
                   LoadCursorW(nullptr, IDC_ARROW), nullptr, nullptr, L"reEnergized-gui", nullptr};
    RegisterClassExW(&wc);
    const float dpi = ImGui_ImplWin32_GetDpiScaleForMonitor(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const int winW = static_cast<int>(1280 * dpi), winH = static_cast<int>(720 * dpi);
    RECT work{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    HWND hwnd = CreateWindowW(wc.lpszClassName, L"reEnergized", WS_POPUP | WS_MINIMIZEBOX,
                              work.left + (work.right - work.left - winW) / 2, work.top + (work.bottom - work.top - winH) / 2,
                              winW, winH, nullptr, nullptr, inst, nullptr);
    const DWORD corner = 2;
    if (FAILED(DwmSetWindowAttribute(hwnd, 33, &corner, sizeof(corner)))) {
        const int r = static_cast<int>(16 * dpi);
        SetWindowRgn(hwnd, CreateRoundRectRgn(0, 0, winW + 1, winH + 1, r, r), FALSE);
    }
    if (!create_device(hwnd)) {
        MessageBoxW(nullptr, L"Direct3D 11 is not available on this system.", L"reEnergized-gui", MB_OK | MB_ICONERROR);
        destroy_device();
        return 1;
    }
    ShowWindow(hwnd, SW_SHOWDEFAULT);
    UpdateWindow(hwnd);

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ImGui::StyleColorsDark();
    gui::Look look;
    static const float kBakes[] = {12, 14, 16, 18, 20, 22, 24, 28, 32, 40, 48, 64, 96};
    look.body = io.Fonts->AddFontFromFileTTF("C:\\Windows\\Fonts\\segoeui.ttf", 18.0f);
    if (!look.body) look.body = io.Fonts->AddFontDefault();
    for (const float px : kBakes)
        if (ImFont* f = load_menu_font(io, px)) look.menuSizes.push_back(f);
    look.menu = look.menuSizes.empty() ? look.body : look.menuSizes.back();
    io.FontDefault = look.body;
    ImGui_ImplWin32_Init(hwnd);
    ImGui_ImplDX11_Init(g_device, g_context);

    ImVec2 bgSize;
    ID3D11ShaderResourceView* backdrop = load_png_resource(103, bgSize);
    look.background = reinterpret_cast<ImTextureID>(backdrop);
    ImVec2 logoSize;
    ID3D11ShaderResourceView* logo = load_png_resource(102, logoSize);
    look.logo = reinterpret_cast<ImTextureID>(logo);
    look.logoSize = logoSize;
    g_cursor = load_cursor_resource(105, static_cast<int>(32 * dpi), 0.38f, 0.11f);
    if (g_cursor) SetCursor(g_cursor);
    look.backgroundSize = bgSize;

    auto cleanup_textures = [&]() {
        if (backdrop) backdrop->Release();
        if (logo) logo->Release();
        if (g_cursor) { DestroyCursor(g_cursor); g_cursor = nullptr; }
    };

    gui::App app(hwnd, look);
    g_app = &app;
    gui::capture_stdio([&app](std::string line) { app.add_line(std::move(line)); });

    std::wstring screenshotPath;
    int selectIndex = 1, previewStage = 0;
    bool previewDlls = false;
    int argc = 0;
    if (LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc)) {
        for (int i = 1; i < argc; ++i) {
            if (std::wstring(argv[i]) == L"--screenshot" && i + 1 < argc) {
                screenshotPath = argv[++i];
            } else if (std::wstring(argv[i]) == L"--select" && i + 1 < argc) {
                selectIndex = _wtoi(argv[++i]);
            } else if (std::wstring(argv[i]) == L"--progress" && i + 1 < argc) {
                previewStage = _wtoi(argv[++i]);
            } else if (std::wstring(argv[i]) == L"--dlls") {
                previewDlls = true;
            }
        }
        LocalFree(argv);
    }

    if (!screenshotPath.empty()) {
        app.set_selected(selectIndex);
        if (previewDlls) app.preview_dlls_only();
        if (previewStage > 0) app.preview_progress(previewStage);
        for (int frame = 0; frame < 30; ++frame) {
            MSG msg;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            ImGui_ImplDX11_NewFrame();
            ImGui_ImplWin32_NewFrame();
            io.DeltaTime = 1.0f / 30.0f;
            ImGui::NewFrame();
            app.frame();
            ImGui::Render();
            const float clear[4] = {0.08f, 0.08f, 0.09f, 1.0f};
            g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
            g_context->ClearRenderTargetView(g_rtv, clear);
            ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
            if (frame == 29) {
                save_backbuffer_png(g_device, g_context, g_swapChain, screenshotPath.c_str());
            }
            g_swapChain->Present(0, 0);
        }
        g_app = nullptr;
        cleanup_textures();
        ImGui_ImplDX11_Shutdown();
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        destroy_device();
        DestroyWindow(hwnd);
        UnregisterClassW(wc.lpszClassName, inst);
        CoUninitialize();
        return 0;
    }

    bool quit = false;
    while (!quit) {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (msg.message == WM_QUIT) quit = true;
        }
        if (quit) break;
        if (g_occluded && g_swapChain->Present(0, DXGI_PRESENT_TEST) == DXGI_STATUS_OCCLUDED) { Sleep(50); continue; }
        g_occluded = false;
        if (g_resizeW && g_resizeH) {
            release_rtv();
            g_swapChain->ResizeBuffers(0, g_resizeW, g_resizeH, DXGI_FORMAT_UNKNOWN, 0);
            g_resizeW = g_resizeH = 0;
            create_rtv();
        }
        ImGui_ImplDX11_NewFrame();
        ImGui_ImplWin32_NewFrame();
        ImGui::NewFrame();
        app.frame();
        if (app.wants_quit()) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        ImGui::Render();
        const float clear[4] = {0.08f, 0.08f, 0.09f, 1.0f};
        g_context->OMSetRenderTargets(1, &g_rtv, nullptr);
        g_context->ClearRenderTargetView(g_rtv, clear);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        g_occluded = g_swapChain->Present(1, 0) == DXGI_STATUS_OCCLUDED;
    }

    g_app = nullptr;
    cleanup_textures();
    ImGui_ImplDX11_Shutdown();
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    destroy_device();
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, inst);
    CoUninitialize();
    return 0;
}
