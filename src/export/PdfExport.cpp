// SPDX-License-Identifier: MIT
#include "PdfExport.h"

#include <windows.h>
#include <d3d11.h>
#include <d2d1_1.h>
#include <documenttarget.h>
#include <dwrite.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cwctype>
#include <filesystem>

#include "AppState.h"
#include "CommandListPaintContext.h"
#include "PdfPagination.h"
#include "Theme.h"
#include "Widgets.h"

using Microsoft::WRL::ComPtr;

namespace jrim {
namespace {

constexpr float kScrollbarW = 10.0f; // 与 Widgets.cpp 的 kScrollbarW 保持一致
constexpr wchar_t kHeaderFont[] = L"DengXian";

bool IsPdfExtension(const std::wstring& path) {
    const std::wstring ext = std::filesystem::path(path).extension().wstring();
    std::wstring lower = ext;
    std::transform(lower.begin(), lower.end(), lower.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return lower == L".pdf";
}

std::wstring LowerPath(const std::wstring& p) {
    std::error_code ec;
    std::filesystem::path abs = std::filesystem::absolute(std::filesystem::path(p), ec);
    if (ec) abs = std::filesystem::path(p);
    std::wstring s = abs.lexically_normal().wstring();
    std::transform(s.begin(), s.end(), s.begin(),
                   [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return s;
}

std::wstring HrHex(HRESULT hr) {
    wchar_t buf[24]{};
    swprintf(buf, 24, L"0x%08lX", static_cast<unsigned long>(hr));
    return buf;
}

void SetError(std::wstring* out, const std::wstring& step, HRESULT hr) {
    if (out) *out = step + L"（HRESULT " + HrHex(hr) + L"）";
}

// 导出期间临时切到打印视图状态；析构时原样恢复，不影响当前标签与持久化。
class PrintStateScope {
public:
    explicit PrintStateScope(const std::shared_ptr<AppState>& state)
        : state_(state), theme_(state->theme), mode_(state->mode),
          fontScale_(state->fontScale) {
        state_->theme = Theme::GoldPrint;
        state_->mode = Mode::Preview;
        state_->fontScale = 1.0f; // 纸面固定 16 DIP（12pt）正文基准
    }
    ~PrintStateScope() {
        state_->theme = theme_;
        state_->mode = mode_;
        state_->fontScale = fontScale_;
    }

private:
    std::shared_ptr<AppState> state_;
    Theme theme_;
    Mode mode_;
    float fontScale_;
};

struct ComApartment {
    ComApartment() {
        hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        balance = SUCCEEDED(hr);
    }
    ~ComApartment() {
        if (balance) CoUninitialize();
    }
    HRESULT hr = E_FAIL;
    bool balance = false;
};

bool MakeD2DDevice(ComPtr<ID2D1Factory1>* factoryOut, ComPtr<ID2D1DeviceContext>* dcOut,
                   std::wstring* errorOut) {
    ComPtr<ID2D1Factory1> factory;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED,
                                   __uuidof(ID2D1Factory1), nullptr,
                                   reinterpret_cast<void**>(factory.GetAddressOf()));
    if (FAILED(hr) || !factory) {
        SetError(errorOut, L"创建 Direct2D 工厂失败", hr);
        return false;
    }

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                  D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    ComPtr<ID3D11Device> d3d;
    for (UINT driver = 0; driver < 2; ++driver) {
        const D3D_DRIVER_TYPE type = driver == 0 ? D3D_DRIVER_TYPE_HARDWARE
                                                 : D3D_DRIVER_TYPE_WARP;
        d3d.Reset();
        hr = D3D11CreateDevice(nullptr, type, nullptr,
                               D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                               static_cast<UINT>(std::size(levels)),
                               D3D11_SDK_VERSION, d3d.GetAddressOf(), nullptr, nullptr);
        if (SUCCEEDED(hr) && d3d) break;
    }
    if (!d3d) {
        SetError(errorOut, L"创建 Direct3D 11 设备失败（硬件与 WARP 均不可用）", hr);
        return false;
    }
    ComPtr<IDXGIDevice> dxgi;
    if (FAILED(d3d.As(&dxgi)) || !dxgi) {
        if (errorOut) *errorOut = L"获取 IDXGIDevice 失败";
        return false;
    }
    ComPtr<ID2D1Device> d2dDevice;
    hr = factory->CreateDevice(dxgi.Get(), d2dDevice.GetAddressOf());
    if (FAILED(hr) || !d2dDevice) {
        SetError(errorOut, L"创建 Direct2D Device 失败", hr);
        return false;
    }
    ComPtr<ID2D1DeviceContext> dc;
    hr = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE,
                                        dc.GetAddressOf());
    if (FAILED(hr) || !dc) {
        SetError(errorOut, L"创建 Direct2D DeviceContext 失败", hr);
        return false;
    }
    dc->SetDpi(96.0f, 96.0f);
    *factoryOut = factory;
    *dcOut = dc;
    return true;
}

} // namespace

bool ExportPdfFile(const std::shared_ptr<AppState>& state, const std::wstring& filePath,
                   const PdfExportOptions& options, std::wstring* errorOut) {
    if (errorOut) errorOut->clear();
    if (!state) {
        if (errorOut) *errorOut = L"当前没有可导出的文档状态。";
        return false;
    }
    if (filePath.empty()) {
        if (errorOut) *errorOut = L"未指定 PDF 保存路径。";
        return false;
    }

    std::wstring outPath = filePath;
    if (!IsPdfExtension(outPath)) outPath += L".pdf";
    if (!state->filePath.empty() && LowerPath(outPath) == LowerPath(state->filePath)) {
        if (errorOut) *errorOut = L"导出路径与当前 Markdown 源文件相同，请另选一个文件名。";
        return false;
    }

    ComApartment com;
    if (FAILED(com.hr) && com.hr != RPC_E_CHANGED_MODE) {
        SetError(errorOut, L"初始化 COM 失败", com.hr);
        return false;
    }

    // 确保流式解析已完成，导出的才是全文而非首屏。
    for (int i = 0; i < 500 && state->parser && !state->parser->Done(); ++i) {
        state->ParseBudget(size_t{1} << 20, 100.0);
    }

    const float pageW = options.pageWidth;
    const float pageH = options.pageHeight;
    const float marginTop = options.marginTop;
    const float marginBottom = options.marginBottom;
    const float contentH = pageH - marginTop - marginBottom;
    if (contentH <= 80.0f || pageW <= 100.0f) {
        if (errorOut) *errorOut = L"页面或页边距参数无效。";
        return false;
    }

    // 1. COM / 文件流 / 系统 PDF 打印目标
    ComPtr<IStream> fileStream;
    HRESULT hr = SHCreateStreamOnFileEx(
        outPath.c_str(), STGM_CREATE | STGM_WRITE | STGM_SHARE_EXCLUSIVE,
        FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, fileStream.GetAddressOf());
    if (FAILED(hr) || !fileStream) {
        SetError(errorOut, L"无法创建输出文件（文件可能被占用或无写入权限）", hr);
        return false;
    }

    ComPtr<IPrintDocumentPackageTargetFactory> packageFactory;
    hr = CoCreateInstance(__uuidof(PrintDocumentPackageTargetFactory), nullptr,
                          CLSCTX_INPROC_SERVER, IID_PPV_ARGS(packageFactory.GetAddressOf()));
    if (FAILED(hr) || !packageFactory) {
        SetError(errorOut, L"无法连接系统打印包服务", hr);
        return false;
    }

    std::wstring jobName = L"Jmark - " + state->fileName;
    ComPtr<IPrintDocumentPackageTarget> target;
    hr = packageFactory->CreateDocumentPackageTargetForPrintJob(
        L"Microsoft Print to PDF", jobName.c_str(), fileStream.Get(), nullptr,
        target.GetAddressOf());
    if (FAILED(hr) || !target) {
        SetError(errorOut, L"无法启动 Microsoft Print to PDF 打印任务", hr);
        return false;
    }

    ComPtr<IWICImagingFactory> wic;
    hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                          IID_PPV_ARGS(wic.GetAddressOf()));
    if (FAILED(hr) || !wic) {
        SetError(errorOut, L"初始化 WIC 失败", hr);
        return false;
    }

    ComPtr<ID2D1Factory1> d2dFactory;
    ComPtr<ID2D1DeviceContext> dc;
    if (!MakeD2DDevice(&d2dFactory, &dc, errorOut)) {
        return false;
    }

    ComPtr<ID2D1Device> d2dDevice;
    dc->GetDevice(d2dDevice.GetAddressOf());
    ComPtr<ID2D1PrintControl> printControl;
    hr = d2dDevice->CreatePrintControl(wic.Get(), target.Get(), nullptr,
                                       printControl.GetAddressOf());
    if (FAILED(hr) || !printControl) {
        SetError(errorOut, L"创建 Direct2D 打印控制器失败", hr);
        return false;
    }

    ComPtr<IDWriteFactory> dwrite;
    hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                             reinterpret_cast<IUnknown**>(dwrite.GetAddressOf()));
    if (FAILED(hr) || !dwrite) {
        SetError(errorOut, L"初始化 DirectWrite 失败", hr);
        return false;
    }

    // 正文文字左缘与宽度：与 PreviewWidget::TextLeft / TextWidth（Mode::Preview）同式
    const float available = pageW - kScrollbarW;
    const float column = std::max(120.0f, std::min(820.0f, available - 64.0f));
    const float textLeft = (available - column) * 0.5f + 18.0f;
    const float textWidth = std::max(120.0f, column - 36.0f);

    // 2. 在同一个预览实例上先测块高度/分页，再逐页重放（printUnits_ 直接复用；
    //    公式位图缓存也在测量步预热）。PrintStateScope 保证退出时恢复主题与缩放。
    const wui::ThemePalette palette = MakeGoldPrintPalette();
    bool ok = true;
    HRESULT pageHr = S_OK;
    {
        PrintStateScope stateScope(state);
        PreviewWidget printPreview(state);
        printPreview.SetPrintBounds(wui::Rect{0.0f, 0.0f, pageW, pageH});
        const auto spans = printPreview.MeasurePrintSpans(palette);
        std::vector<PageSpan> spansIn;
        spansIn.reserve(spans.size());
        for (const auto& s : spans) {
            PageSpan p;
            p.top = s.top;
            p.bottom = s.bottom;
            p.keepWithNext = s.keepWithNext;
            p.lineOffset = s.lineOffset;
            p.linePitch = s.linePitch;
            spansIn.push_back(p);
        }
        const std::vector<PageSlice> slices = PaginateSlices(spansIn, contentH);
        if (slices.empty()) {
            printControl.Reset();
            target.Reset();
            fileStream.Reset();
            DeleteFileW(outPath.c_str());
            if (errorOut) *errorOut = L"分页失败：未能生成任何页面。";
            return false;
        }

        CommandListPaintContext paintCtx(dc.Get(), dwrite.Get());
        paintCtx.SetPalette(palette);

        const wui::Color muted{0, 0, 0, 1.0f, wui::Token::TextDisabled};

        for (size_t i = 0; i < slices.size(); ++i) {
            paintCtx.BeginPage(); // 释放上一页已提交位图的引用
            ComPtr<ID2D1CommandList> commandList;
            hr = dc->CreateCommandList(commandList.GetAddressOf());
            if (FAILED(hr) || !commandList) {
                ok = false; pageHr = hr; break;
            }
            dc->SetTarget(commandList.Get());
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));

            // 裁剪高度必须与本页实际 slice 跨度一致：当硬切吸附行间隙使 sliceBottom
            // 小于 limit 时，若仍按满页 contentH 裁剪，sliceBottom 之后的下一行上半截
            // 会被多画出来，与下一页顶部重复。严格按 slice 区间裁剪保证无缝拼接。
            const float sliceH = slices[i].bottom - slices[i].top;
            paintCtx.PushClip(wui::Rect{0.0f, marginTop, pageW, std::min(contentH, sliceH)});
            printPreview.PaintPrintSlice(paintCtx, palette, slices[i].top,
                                         slices[i].bottom, marginTop);
            paintCtx.PopClip();

            // 顶部不再画页眉（文件名与横线均已按需求去掉），只保留页脚居中页码。
            if (options.headerFooter) {
                const std::wstring pageLabel = std::to_wstring(i + 1) + L" / " +
                                              std::to_wstring(slices.size());
                paintCtx.DrawTextSingleLine(pageLabel,
                    wui::Rect{textLeft, pageH - marginBottom + 12.0f, textWidth, 22.0f},
                    muted, 11.5f, wui::WeightNormal, wui::TextAlign::Center,
                    kHeaderFont, false);
            }
            if (options.colophon && i + 1 == slices.size()) {
                // 与页码同一视觉中线（页脚带中心），右缘对齐正文右边界
                printPreview.PaintPrintColophon(
                    paintCtx, textLeft + textWidth, pageH - marginBottom + 23.0f);
            }

            const HRESULT endHr = dc->EndDraw();
            const HRESULT closeHr = commandList->Close();
            dc->SetTarget(nullptr);
            if (FAILED(endHr) || FAILED(closeHr)) {
                ok = false;
                pageHr = FAILED(endHr) ? endHr : closeHr;
                break;
            }
            hr = printControl->AddPage(commandList.Get(),
                                       D2D1::SizeF(pageW, pageH), nullptr);
            if (FAILED(hr)) {
                ok = false;
                pageHr = hr;
                break;
            }
        }
    }

    if (ok && FAILED(printControl->Close())) {
        ok = false;
        pageHr = E_FAIL;
    }
    printControl.Reset();
    target.Reset();

    if (ok) {
        const HRESULT commitHr = fileStream->Commit(STGC_DEFAULT);
        if (FAILED(commitHr)) {
            ok = false;
            pageHr = commitHr;
        }
    }
    fileStream.Reset();

    if (!ok) {
        DeleteFileW(outPath.c_str());
        SetError(errorOut, L"PDF 打印管线写入失败（Microsoft Print to PDF 可能未安装或已被禁用）",
                 pageHr);
        return false;
    }
    return true;
}

} // namespace jrim
