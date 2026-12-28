#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include "theme.hpp"
#include <cmath>
#include <iostream>

#define CHECK(expr) do { \
    if (!(expr)) { \
        std::cerr << "FAIL at line " << __LINE__ << ": " #expr "\n"; \
        return 1; \
    } \
} while (0)

int main(int argc, char** argv) {
    using namespace restcue::theme;

    // Verify lazy GDI+ startup/shutdown cycle stability
    Runtime rt;
    CHECK(!rt.ok());
    CHECK(rt.startup());
    CHECK(rt.ok());

    HDC screen = GetDC(nullptr);
    CHECK(screen != nullptr);

    {
        OverlayScene scene;
        const RECT mon{0, 0, 1920, 1080};
        const RECT bounds = restCardBounds(mon, 96);
        const int w = bounds.right - bounds.left;
        const int h = bounds.bottom - bounds.top;
        CHECK(w == 440 && h == 500);
        // Ring center aligns with monitor center (960, 540)
        CHECK(bounds.left + w / 2 == 960);
        CHECK(bounds.top + w / 2 == 540);

        const Surface* card = scene.renderCard(screen, w, h, L"00:10", 0.75f, 10'000, false, 10'000, true);
        CHECK(card != nullptr && card->bits() != nullptr);

        // Corner pixel must remain completely transparent (alpha == 0)
        const BYTE* px = card->bits();
        CHECK(px[3] == 0);

        // Top of progress ring (x=220, y=24) must have opaque teal-green pixels
        const int ringIdx = (24 * w + 220) * 4;
        CHECK(px[ringIdx + 3] > 200);
        CHECK(px[ringIdx + 1] > px[ringIdx + 2]); // green > red

        // Verify DirectWrite text actually painted opaque white glyphs in the hint area
        int textLitPixels = 0;
        for (int y = 452; y < 486; ++y) {
            for (int x = 118; x < 350; ++x) {
                const int idx = (y * w + x) * 4;
                if (px[idx + 3] > 180 && px[idx] > 160 && px[idx + 1] > 160 && px[idx + 2] > 160) {
                    ++textLitPixels;
                }
            }
        }
        CHECK(textLitPixels > 200);

        if (argc >= 2) {
            const RECT mon120{0, 0, 1280, 800};
            const RECT b120 = restCardBounds(mon120, 120);
            const int bw = b120.right - b120.left;
            const int bh = b120.bottom - b120.top;
            Surface comp;
            if (comp.resize(screen, 800, 720)) {
                scene.paintShade(comp.dc(), 800, 720);
                const Surface* card120 = scene.renderCard(screen, bw, bh, L"00:08", 0.80f, 8000, false, 10000, true);
                if (card120) {
                    Gdiplus::Bitmap cardBmp(card120->width(), card120->height(), card120->width() * 4,
                                            PixelFormat32bppPARGB, card120->bits());
                    Gdiplus::Graphics cg(comp.dc());
                    setup(cg);
                    cg.DrawImage(&cardBmp, (800 - bw) / 2, (720 - bh) / 2, bw, bh);
                }
                Gdiplus::Bitmap outImg(800, 720, 800 * 4, PixelFormat32bppRGB, comp.bits());
                const CLSID png{0x557cf406, 0x1a04, 0x11d3, {0x9a, 0x73, 0x00, 0x00, 0xf8, 0x1e, 0xf3, 0x2e}};
                std::wstring outPath;
                for (const char* p = argv[1]; *p; ++p) outPath.push_back(static_cast<wchar_t>(*p));
                CHECK(outImg.Save(outPath.c_str(), &png, nullptr) == Gdiplus::Ok);
            }
        }

        // Caption transition checks (Chinese & English)
        CHECK(std::wstring(restCueCaption(30'000, 45'000, true)) == L"休息一下，看看远处");
        CHECK(std::wstring(restCueCaption(15'000, 45'000, true)) == L"眨眨眼，准备继续吧");
        CHECK(std::wstring(restCueCaption(3'000, 10'000, true)) == L"眨眨眼，准备继续吧");
        CHECK(std::wstring(restCueCaption(5'000, 10'000, false)) == L"Rest your eyes, look far away");
        CHECK(std::wstring(restCueCaption(3'000, 10'000, false)) == L"Blink softly, get ready");

        scene.clear();
    }

    // Second startup/shutdown cycle verification
    rt.shutdown();
    CHECK(!rt.ok());
    CHECK(rt.startup());
    CHECK(rt.ok());
    rt.shutdown();

    ReleaseDC(nullptr, screen);
    std::cout << "overlay_tests passed\n";
    return 0;
}
