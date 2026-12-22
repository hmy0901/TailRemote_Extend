#include "ViewerUi.h"
#include <algorithm>
#include <cstdio>

namespace tv::viewer {
namespace {

std::wstring wide(const std::string& s) {
    return utf8ToWide(s);
}

void fillRound(ID2D1DeviceContext* dc, float x, float y, float w, float h, float r,
               ID2D1Brush* fill, ID2D1Brush* stroke = nullptr, float strokeW = 1.0f) {
    const D2D1_ROUNDED_RECT rr{D2D1::RectF(x, y, x + w, y + h), r, r};
    if (fill) dc->FillRoundedRectangle(rr, fill);
    if (stroke) dc->DrawRoundedRectangle(rr, stroke, strokeW);
}

void drawText(ID2D1DeviceContext* dc, IDWriteFactory* dw, const std::wstring& text,
              float x, float y, float w, float h, float size, ID2D1Brush* brush,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL) {
    if (!dc || !dw || !brush || text.empty()) return;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
    if (FAILED(dw->CreateTextFormat(L"Microsoft JhengHei UI", nullptr, weight,
                                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                    size, L"zh-TW", &fmt))) {
        return;
    }
    fmt->SetTextAlignment(align);
    fmt->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    dc->DrawTextW(text.c_str(), static_cast<UINT32>(text.size()), fmt.Get(),
                  D2D1::RectF(x, y, x + w, y + h), brush);
}

void drawPillButton(ID2D1DeviceContext* dc, IDWriteFactory* dw,
                    float x, float y, float w, float h, const std::wstring& label,
                    bool active, ID2D1SolidColorBrush* bgIdle, ID2D1SolidColorBrush* bgActive,
                    ID2D1SolidColorBrush* border, ID2D1SolidColorBrush* textBrush, float fontSize = 11.5f) {
    fillRound(dc, x, y, w, h, 7.0f, active ? bgActive : bgIdle, border, active ? 1.5f : 1.0f);
    drawText(dc, dw, label, x + 4.0f, y, w - 8.0f, h, fontSize, textBrush,
             DWRITE_TEXT_ALIGNMENT_CENTER, active ? DWRITE_FONT_WEIGHT_SEMI_BOLD : DWRITE_FONT_WEIGHT_NORMAL);
}

} // namespace

void ViewerUi::addTarget(UiButtonId id, float x, float y, float w, float h, int param) {
    targets_.push_back({id, {x, y, w, h}, param});
}

UiButtonId ViewerUi::hitTest(float x, float y, int& outParam) const noexcept {
    for (auto it = targets_.rbegin(); it != targets_.rend(); ++it) {
        if (it->rect.contains(x, y)) {
            outParam = it->param;
            return it->id;
        }
    }
    outParam = 0;
    return UiButtonId::None;
}

void ViewerUi::drawHome(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                        const ViewerConfig& cfg, const ViewerUiState& st,
                        const std::string& urlDraft, const std::string& passcodeDraft) {
    targets_.clear();
    if (!dc || !dw) return;
    const bool zh = isZh(cfg);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bgCard, bgInput, bgBtn, bgAccent, bgDanger, border, textHi, textMid, textOk, textErr;
    dc->CreateSolidColorBrush(D2D1::ColorF(0.082f, 0.090f, 0.114f, 0.96f), &bgCard);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.055f, 0.060f, 0.078f, 1.0f), &bgInput);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.157f, 0.196f, 1.0f), &bgBtn);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.388f, 0.922f, 1.0f), &bgAccent);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.65f, 0.15f, 0.15f, 1.0f), &bgDanger);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.22f, 0.25f, 0.32f, 0.9f), &border);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.98f, 1.0f), &textHi);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.62f, 0.66f, 0.74f, 1.0f), &textMid);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.20f, 0.82f, 0.50f, 1.0f), &textOk);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.42f, 0.42f, 1.0f), &textErr);

    const float pad = 28.0f;
    const float maxW = std::min(static_cast<float>(w) - pad * 2.0f, 920.0f);
    const float left = (static_cast<float>(w) - maxW) * 0.5f;
    float y = 28.0f;

    // Header
    drawText(dc, dw, L"TailRemote_Extend", left, y, 420.0f, 34.0f, 24.0f, textHi.Get(),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_BOLD);
    drawText(dc, dw, zh ? L"原生 Windows 接收端 v0.2.0-alpha.1 · D3D11 + Media Foundation + TailRTC"
                        : L"Native Windows Viewer v0.2.0-alpha.1 · D3D11 + Media Foundation + TailRTC",
             left, y + 32.0f, 620.0f, 20.0f, 12.0f, textMid.Get());

    drawPillButton(dc, dw, left + maxW - 110.0f, y + 6.0f, 110.0f, 32.0f,
                   zh ? L"EN / 繁中" : L"繁中 / EN", false, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
    addTarget(UiButtonId::HomeLangToggle, left + maxW - 110.0f, y + 6.0f, 110.0f, 32.0f);
    y += 72.0f;

    // Connect card
    fillRound(dc, left, y, maxW, 108.0f, 12.0f, bgCard.Get(), border.Get(), 1.0f);
    drawText(dc, dw, zh ? L"連線到 Windows 主機（Tailscale HTTPS 或區域網路 Direct HTTP）"
                        : L"Connect to Windows Host (Tailscale HTTPS or LAN Direct HTTP)",
             left + 18.0f, y + 12.0f, maxW - 36.0f, 22.0f, 13.0f, textHi.Get(),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_SEMI_BOLD);

    const float inputW = maxW - 180.0f;
    fillRound(dc, left + 18.0f, y + 42.0f, inputW, 38.0f, 8.0f, bgInput.Get(), border.Get(), 1.2f);
    const std::wstring shownUrl = urlDraft.empty()
        ? (zh ? L"例如：my-pc.tailnet.ts.net:7443 或 http://192.168.1.50:17582"
              : L"e.g. my-pc.tailnet.ts.net:7443 or http://192.168.1.50:17582")
        : wide(urlDraft);
    drawText(dc, dw, shownUrl, left + 30.0f, y + 42.0f, inputW - 24.0f, 38.0f, 13.0f,
             urlDraft.empty() ? textMid.Get() : textHi.Get());

    drawPillButton(dc, dw, left + 28.0f + inputW, y + 42.0f, 134.0f, 38.0f,
                   st.busy ? (zh ? L"連線中…" : L"Connecting…") : (zh ? L"立即連線" : L"Connect"),
                   true, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get(), 13.0f);
    addTarget(UiButtonId::HomeConnect, left + 28.0f + inputW, y + 42.0f, 134.0f, 38.0f);

    if (!st.errorBanner.empty()) {
        drawText(dc, dw, wide(st.errorBanner), left + 18.0f, y + 84.0f, maxW - 36.0f, 20.0f, 11.5f, textErr.Get());
    } else if (!st.statusBanner.empty()) {
        drawText(dc, dw, wide(st.statusBanner), left + 18.0f, y + 84.0f, maxW - 36.0f, 20.0f, 11.5f, textOk.Get());
    }
    y += 126.0f;

    // Two columns: Favorites/History + Settings/Updates
    const float colGap = 18.0f;
    const float leftW = maxW * 0.56f;
    const float rightW = maxW - leftW - colGap;
    const float panelH = std::max(260.0f, static_cast<float>(h) - y - 28.0f);

    fillRound(dc, left, y, leftW, panelH, 12.0f, bgCard.Get(), border.Get(), 1.0f);
    drawText(dc, dw, zh ? L"收藏主機與連線紀錄" : L"Favorites & Recent Hosts",
             left + 16.0f, y + 12.0f, leftW - 32.0f, 24.0f, 13.5f, textHi.Get(),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_SEMI_BOLD);

    float hy = y + 46.0f;
    if (cfg.hosts.empty()) {
        drawText(dc, dw, zh ? L"尚無紀錄。連線後會自動儲存至此。"
                            : L"No hosts yet. Connected hosts appear here.",
                 left + 16.0f, hy, leftW - 32.0f, 28.0f, 12.0f, textMid.Get());
    } else {
        for (size_t i = 0; i < cfg.hosts.size() && hy + 44.0f < y + panelH - 12.0f; ++i) {
            const auto& host = cfg.hosts[i];
            const float rowW = leftW - 32.0f;
            fillRound(dc, left + 16.0f, hy, rowW - 84.0f, 38.0f, 8.0f, bgInput.Get(), border.Get(), 1.0f);
            drawText(dc, dw, wide(host.favorite ? ("★ " + host.label) : host.label),
                     left + 26.0f, hy, rowW - 104.0f, 38.0f, 12.0f, textHi.Get());
            addTarget(UiButtonId::HomeHostConnectBase, left + 16.0f, hy, rowW - 84.0f, 38.0f, static_cast<int>(i));

            drawPillButton(dc, dw, left + 16.0f + rowW - 78.0f, hy, 36.0f, 38.0f,
                           host.favorite ? L"★" : L"☆", host.favorite, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
            addTarget(UiButtonId::HomeHostFavBase, left + 16.0f + rowW - 78.0f, hy, 36.0f, 38.0f, static_cast<int>(i));

            drawPillButton(dc, dw, left + 16.0f + rowW - 36.0f, hy, 36.0f, 38.0f,
                           L"×", false, bgBtn.Get(), bgDanger.Get(), border.Get(), textErr.Get());
            addTarget(UiButtonId::HomeHostDelBase, left + 16.0f + rowW - 36.0f, hy, 36.0f, 38.0f, static_cast<int>(i));
            hy += 46.0f;
        }
    }

    // Right column: Preferences & Updates
    const float rx = left + leftW + colGap;
    fillRound(dc, rx, y, rightW, panelH, 12.0f, bgCard.Get(), border.Get(), 1.0f);
    float ry = y + 14.0f;
    drawText(dc, dw, zh ? L"連線與更新設定" : L"Settings & Updates",
             rx + 16.0f, ry, rightW - 32.0f, 24.0f, 13.5f, textHi.Get(),
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    ry += 38.0f;

    drawPillButton(dc, dw, rx + 16.0f, ry, rightW - 32.0f, 32.0f,
                   cfg.autoExtendOnConnect
                       ? (zh ? L"連線後自動建立延伸螢幕：開啟" : L"Auto-extend display on connect: ON")
                       : (zh ? L"連線後自動建立延伸螢幕：關閉" : L"Auto-extend display on connect: OFF"),
                   cfg.autoExtendOnConnect, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
    addTarget(UiButtonId::HomeAutoExtendToggle, rx + 16.0f, ry, rightW - 32.0f, 32.0f);
    ry += 44.0f;

    drawText(dc, dw, zh ? L"更新通道（ECDSA P-256 簽章驗證）" : L"Update Channel (ECDSA P-256 Verified)",
             rx + 16.0f, ry, rightW - 32.0f, 20.0f, 11.5f, textMid.Get());
    ry += 24.0f;
    const float halfW = (rightW - 40.0f) * 0.5f;
    drawPillButton(dc, dw, rx + 16.0f, ry, halfW, 32.0f,
                   zh ? L"Stable 穩定版" : L"Stable", cfg.updateChannel == "stable",
                   bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
    addTarget(UiButtonId::HomeChannelStable, rx + 16.0f, ry, halfW, 32.0f);
    drawPillButton(dc, dw, rx + 24.0f + halfW, ry, halfW, 32.0f,
                   zh ? L"Beta / Alpha 測試版" : L"Beta / Alpha", cfg.updateChannel == "beta",
                   bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
    addTarget(UiButtonId::HomeChannelBeta, rx + 24.0f + halfW, ry, halfW, 32.0f);
    ry += 44.0f;

    drawPillButton(dc, dw, rx + 16.0f, ry, rightW - 32.0f, 32.0f,
                   zh ? L"立即檢查更新" : L"Check for Updates", false,
                   bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
    addTarget(UiButtonId::HomeCheckUpdate, rx + 16.0f, ry, rightW - 32.0f, 32.0f);
    ry += 40.0f;

    if (st.updateStatus.updateAvailable) {
        drawText(dc, dw, wide((zh ? "發現新版 v" : "Update available: v") + st.updateStatus.availableVersion),
                 rx + 16.0f, ry, rightW - 32.0f, 22.0f, 12.0f, textOk.Get());
        ry += 26.0f;
        drawPillButton(dc, dw, rx + 16.0f, ry, rightW - 32.0f, 32.0f,
                       zh ? L"下載並驗證安裝" : L"Download & Verify Install", true,
                       bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
        addTarget(UiButtonId::HomeInstallUpdate, rx + 16.0f, ry, rightW - 32.0f, 32.0f);
    } else if (!st.updateStatus.error.empty()) {
        drawText(dc, dw, wide(st.updateStatus.error), rx + 16.0f, ry, rightW - 32.0f, 22.0f, 11.0f, textErr.Get());
    } else if (st.updateStatus.checked) {
        drawText(dc, dw, zh ? L"目前已是最新版本" : L"Already up to date",
                 rx + 16.0f, ry, rightW - 32.0f, 22.0f, 11.5f, textOk.Get());
    }

    drawText(dc, dw, wide((zh ? "解除輸入捕捉快捷鍵：" : "Release capture hotkey: ") + cfg.releaseCaptureHotkey),
             rx + 16.0f, y + panelH - 34.0f, rightW - 32.0f, 22.0f, 11.0f, textMid.Get());

    // Optional passcode modal for LAN Direct
    if (st.passcodePrompt) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> dim;
        dc->CreateSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.65f), &dim);
        dc->FillRectangle(D2D1::RectF(0, 0, static_cast<float>(w), static_cast<float>(h)), dim.Get());

        const float mw = 400.0f, mh = 180.0f;
        const float mx = (w - mw) * 0.5f, my = (h - mh) * 0.5f;
        fillRound(dc, mx, my, mw, mh, 12.0f, bgCard.Get(), border.Get(), 1.5f);
        drawText(dc, dw, zh ? L"區域網路 Direct 連線密碼" : L"LAN Direct Passcode",
                 mx + 20.0f, my + 16.0f, mw - 40.0f, 26.0f, 14.5f, textHi.Get(),
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        fillRound(dc, mx + 20.0f, my + 56.0f, mw - 40.0f, 38.0f, 8.0f, bgInput.Get(), border.Get(), 1.2f);
        std::wstring masked(passcodeDraft.size(), L'•');
        drawText(dc, dw, masked.empty() ? (zh ? L"請輸入主機面板顯示的密碼" : L"Enter passcode from host panel") : masked,
                 mx + 32.0f, my + 56.0f, mw - 64.0f, 38.0f, 13.0f, masked.empty() ? textMid.Get() : textHi.Get());
        drawPillButton(dc, dw, mx + mw - 230.0f, my + 120.0f, 96.0f, 34.0f,
                       zh ? L"取消" : L"Cancel", false, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
        addTarget(UiButtonId::PasscodeCancel, mx + mw - 230.0f, my + 120.0f, 96.0f, 34.0f);
        drawPillButton(dc, dw, mx + mw - 120.0f, my + 120.0f, 100.0f, 34.0f,
                       zh ? L"驗證連線" : L"Sign In", true, bgBtn.Get(), bgAccent.Get(), border.Get(), textHi.Get());
        addTarget(UiButtonId::PasscodeSubmit, mx + mw - 120.0f, my + 120.0f, 100.0f, 34.0f);
    }
}

void ViewerUi::drawSessionOverlay(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                                  const ViewerConfig& cfg, const ViewerUiState& st) {
    targets_.clear();
    if (!dc || !dw) return;
    const bool zh = isZh(cfg);

    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> bgBar, bgBtn, bgActive, bgDanger, border, textHi, textMid, textOk;
    dc->CreateSolidColorBrush(D2D1::ColorF(0.06f, 0.07f, 0.095f, 0.90f), &bgBar);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.160f, 0.205f, 0.95f), &bgBtn);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.145f, 0.388f, 0.922f, 0.98f), &bgActive);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.72f, 0.17f, 0.17f, 0.95f), &bgDanger);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.28f, 0.32f, 0.40f, 0.85f), &border);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.96f, 0.97f, 0.99f, 1.0f), &textHi);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.68f, 0.72f, 0.80f, 1.0f), &textMid);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.24f, 0.84f, 0.54f, 1.0f), &textOk);

    const bool dockBottom = (cfg.toolbarDock == "bottom");
    const float barY = dockBottom ? (static_cast<float>(h) - 52.0f) : 10.0f;

    if (st.toolbarCollapsed) {
        const float px = (w - 130.0f) * 0.5f;
        fillRound(dc, px, barY, 130.0f, 34.0f, 17.0f, bgBar.Get(), border.Get(), 1.2f);
        drawText(dc, dw, zh ? L"≡ 展開工具列" : L"≡ Toolbar", px, barY, 130.0f, 34.0f, 12.0f, textHi.Get(),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        addTarget(UiButtonId::TbCollapseToggle, px, barY, 130.0f, 34.0f);
    } else {
        const float bh = 40.0f;
        const float bw = std::min(static_cast<float>(w) - 20.0f, 1240.0f);
        const float bx = (static_cast<float>(w) - bw) * 0.5f;
        fillRound(dc, bx, barY, bw, bh, 12.0f, bgBar.Get(), border.Get(), 1.1f);

        float x = bx + 6.0f;
        const float by = barY + 6.0f;
        const float ch = 28.0f;
        auto btn = [&](UiButtonId id, float width, const std::wstring& label, bool active, bool danger = false) {
            if (x + width > bx + bw - 4.0f) return;
            drawPillButton(dc, dw, x, by, width, ch, label, active,
                           danger ? bgDanger.Get() : bgBtn.Get(),
                           bgActive.Get(), border.Get(), textHi.Get(), 10.8f);
            addTarget(id, x, by, width, ch);
            x += width + 4.0f;
        };

        btn(UiButtonId::TbCollapseToggle, 28, L"▴", false);
        // Display switching
        btn(UiButtonId::TbDisplayPrimary, 46, zh ? L"主螢幕" : L"Pri", st.viewMode == tv::layout::ViewMode::Primary);
        btn(UiButtonId::TbDisplayExtended, 42, zh ? L"延伸" : L"Ext", st.viewMode == tv::layout::ViewMode::Extended);
        btn(UiButtonId::TbDisplaySingle, 42, zh ? L"指定" : L"One", st.viewMode == tv::layout::ViewMode::Single);
        btn(UiButtonId::TbDisplayAll, 42, zh ? L"全部" : L"All", st.viewMode == tv::layout::ViewMode::All);
        btn(UiButtonId::TbAddVirtual, 42, L"+VDD", false);
        // Operation mode (ALWAYS 1 click visible!)
        btn(UiButtonId::TbModeDesktop, 44, zh ? L"桌面" : L"PC", st.opMode == tv::input::OpMode::DesktopNative);
        btn(UiButtonId::TbModeRdp, 42, L"RDP", st.opMode == tv::input::OpMode::RdpTouch);
        btn(UiButtonId::TbModeTeamViewer, 36, L"TV", st.opMode == tv::input::OpMode::TeamViewerTouch);
        // Layout
        btn(UiButtonId::TbLayoutHorizontal, 44, L"32:9", st.arrangement == tv::layout::Arrangement::Horizontal);
        btn(UiButtonId::TbLayoutVertical, 38, zh ? L"垂直" : L"Vert", st.arrangement == tv::layout::Arrangement::Vertical);
        btn(UiButtonId::TbLayoutActual, 42, zh ? L"拓撲" : L"Topo", st.arrangement == tv::layout::Arrangement::Actual);
        // Zoom 25-400%
        btn(UiButtonId::TbZoomOut, 26, L"−", false);
        char zbuf[16]{};
        std::snprintf(zbuf, sizeof(zbuf), "%d%%", static_cast<int>(st.zoom * 100.0f + 0.5f));
        drawText(dc, dw, wide(zbuf), x, by, 40, ch, 10.5f, textMid.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);
        x += 42.0f;
        btn(UiButtonId::TbZoomIn, 26, L"+", false);
        btn(UiButtonId::TbZoomFit, 40, zh ? L"適應" : L"Fit", st.zoomMode == tv::layout::ZoomMode::Fit);
        btn(UiButtonId::TbZoom1to1, 32, L"1:1", st.zoomMode == tv::layout::ZoomMode::Actual1to1);
        // Capture & shortcuts
        btn(UiButtonId::TbCaptureToggle, 48, st.captureActive ? (zh ? L"捕捉中" : L"Cap*") : (zh ? L"捕捉" : L"Cap"), st.captureActive);
        btn(UiButtonId::TbSendSas, 38, L"SAS", false);
        btn(UiButtonId::TbSendWin, 34, L"Win", false);
        btn(UiButtonId::TbClipboardSync, 44, zh ? L"剪貼簿" : L"Clip", false);
        // Performance
        const std::wstring fpsLbl = (cfg.preferredFps == 0) ? L"Auto" : (std::to_wstring(cfg.preferredFps) + L"F");
        btn(UiButtonId::TbCycleFps, 40, fpsLbl, false);
        const std::wstring profLbl = (cfg.perfProfile == "low-latency") ? (zh ? L"低延遲" : L"LowL")
                                   : (cfg.perfProfile == "quality") ? (zh ? L"畫質" : L"HQ") : (zh ? L"平衡" : L"Bal");
        btn(UiButtonId::TbCycleProfile, 46, profLbl, false);
        btn(UiButtonId::TbToggleHud, 38, L"HUD", st.showHud);
        btn(UiButtonId::TbToggleDock, 26, dockBottom ? L"↑" : L"↓", false);
        btn(UiButtonId::TbFullscreen, 34, L"F11", st.fullscreen);
        btn(UiButtonId::TbDisconnect, 48, zh ? L"斷線" : L"Exit", false, true);
    }

    // Diagnostics HUD (clearly distinguishing RTT from Est. Pipeline E2E)
    if (st.showHud) {
        const float hw = 286.0f, hh = 112.0f;
        const float hx = 14.0f;
        const float hy = dockBottom ? 14.0f : 60.0f;
        fillRound(dc, hx, hy, hw, hh, 10.0f, bgBar.Get(), border.Get(), 1.0f);

        char l1[128]{}, l2[128]{}, l3[128]{}, l4[128]{};
        std::snprintf(l1, sizeof(l1), "%s | %s (%s)",
                      st.diag.networkPath.c_str(), st.diag.videoCodec.c_str(),
                      st.diag.decoderHw ? "HW" : "SW");
        std::snprintf(l2, sizeof(l2), "FPS Cap %.0f | Enc %.0f | Dec %.0f | Ren %.0f",
                      st.diag.captureFps, st.diag.encodeFps, st.diag.decodeFps, st.diag.renderFps);
        std::snprintf(l3, sizeof(l3), "RTT: %.1f ms | Est E2E: %.1f ms",
                      st.diag.rttMs, st.diag.estE2eMs);
        std::snprintf(l4, sizeof(l4), "Loss %llu | NACK %llu | Drop %d | %.1f Mbps",
                      static_cast<unsigned long long>(st.diag.packetsLost),
                      static_cast<unsigned long long>(st.diag.nacksSent),
                      st.diag.staleDrops, st.diag.bitrateMbps);

        drawText(dc, dw, wide(l1), hx + 12.0f, hy + 8.0f, hw - 24.0f, 20.0f, 11.5f, textOk.Get(),
                 DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_FONT_WEIGHT_SEMI_BOLD);
        drawText(dc, dw, wide(l2), hx + 12.0f, hy + 32.0f, hw - 24.0f, 20.0f, 11.0f, textHi.Get());
        drawText(dc, dw, wide(l3), hx + 12.0f, hy + 56.0f, hw - 24.0f, 20.0f, 11.0f, textHi.Get());
        drawText(dc, dw, wide(l4), hx + 12.0f, hy + 80.0f, hw - 24.0f, 20.0f, 10.5f, textMid.Get());
    }
}

void ViewerUi::drawDemoWorkspace(ID2D1DeviceContext* dc, IDWriteFactory* dw, int w, int h,
                                 const ViewerConfig& cfg, const ViewerUiState& st) {
    if (!dc || !dw) return;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> tileA, tileB, border, textHi, textMid;
    dc->CreateSolidColorBrush(D2D1::ColorF(0.10f, 0.14f, 0.24f, 1.0f), &tileA);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.09f, 0.18f, 0.17f, 1.0f), &tileB);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.32f, 0.45f, 0.72f, 0.85f), &border);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.95f, 0.96f, 0.99f, 1.0f), &textHi);
    dc->CreateSolidColorBrush(D2D1::ColorF(0.68f, 0.74f, 0.84f, 1.0f), &textMid);

    // Sample 32:9 side-by-side placeholder tiles for headless CI layout rendering check
    const float tw = (w - 60.0f) * 0.5f;
    const float th = tw * (1080.0f / 1920.0f);
    const float ty = (h - th) * 0.5f + 20.0f;
    fillRound(dc, 24.0f, ty, tw, th, 8.0f, tileA.Get(), border.Get(), 1.5f);
    fillRound(dc, 36.0f + tw, ty, tw, th, 8.0f, tileB.Get(), border.Get(), 1.5f);

    drawText(dc, dw, L"Display 1 · Primary (1920×1080) [UI Layout Verification]",
             24.0f, ty + th * 0.42f, tw, 30.0f, 15.0f, textHi.Get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    drawText(dc, dw, L"Display 2 · Extended VDD (1920×1080) → Stitched 3840×1080 (32:9)",
             36.0f + tw, ty + th * 0.42f, tw, 30.0f, 15.0f, textHi.Get(), DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    drawText(dc, dw, L"NOTE: Offscreen D3D11 WARP UI layout snapshot — NOT live GPU stream footage",
             24.0f, ty + th + 12.0f, static_cast<float>(w) - 48.0f, 24.0f, 12.0f, textMid.Get(), DWRITE_TEXT_ALIGNMENT_CENTER);

    drawSessionOverlay(dc, dw, w, h, cfg, st);
}

} // namespace tv::viewer
