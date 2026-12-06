// Desktop Studio QML host - Phase 2 go/no-go spike.
//   QmlHostSpike --render <qml> <out.png> [--size WxH] [--frames N]
//   QmlHostSpike --window-test [--qml probe.qml] [--out dir] [--hold ms]
// Backend is chosen by the usual QSG_RHI_BACKEND env var (d3d11 default, opengl, ...).

#include <windows.h>
#include <shellapi.h>
#include <dwmapi.h>

#include <QGuiApplication>
#include <QQmlEngine>
#include <QQmlComponent>
#include <QQuickItem>
#include <QQuickWindow>
#include <QQuickView>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickGraphicsDevice>
#include <QScreen>
#include <QImage>
#include <QDir>
#include <QFileInfo>
#include <QElapsedTimer>
#include <QThread>
#include <rhi/qrhi.h>

#include <atomic>
#include <cstdio>
#include <cmath>
#include <memory>
#include <thread>

#ifndef SPIKE_QML_DIR
#define SPIKE_QML_DIR ""
#endif

static void pump(int ms)
{
    QElapsedTimer t;
    t.start();
    do {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        Sleep(5);
    } while (t.elapsed() < ms);
}

static const char *apiName(QSGRendererInterface::GraphicsApi api)
{
    switch (api) {
    case QSGRendererInterface::Direct3D11: return "d3d11";
    case QSGRendererInterface::Direct3D12: return "d3d12";
    case QSGRendererInterface::OpenGL: return "opengl";
    case QSGRendererInterface::Vulkan: return "vulkan";
    case QSGRendererInterface::Software: return "software";
    case QSGRendererInterface::Null: return "null";
    default: return "other";
    }
}

static void printQmlErrors(const QList<QQmlError> &errs)
{
    for (const auto &e : errs)
        std::fprintf(stderr, "QML: %s\n", qPrintable(e.toString()));
}

// ---------------------------------------------------------------- --render
static int runRender(const QString &qmlPath, const QString &outPath, QSize size, int frames)
{
    QQmlEngine engine;
    QQuickRenderControl rc;
    QQuickWindow win(&rc);
    win.setColor(Qt::transparent);
    win.setGeometry(0, 0, size.width(), size.height());

    QQmlComponent comp(&engine, QUrl::fromLocalFile(QFileInfo(qmlPath).absoluteFilePath()));
    if (comp.isError()) { printQmlErrors(comp.errors()); return 2; }
    QObject *obj = comp.create();
    if (!obj) { printQmlErrors(comp.errors()); return 2; }
    auto *root = qobject_cast<QQuickItem *>(obj);
    if (!root) { std::fprintf(stderr, "root is not an Item\n"); return 2; }
    root->setParentItem(win.contentItem());
    win.contentItem()->setSize(size);
    root->setSize(size);

    if (!rc.initialize()) { std::fprintf(stderr, "QQuickRenderControl::initialize failed\n"); return 3; }
    QRhi *rhi = rc.rhi();
    std::printf("render: backend=%s (%s)\n", apiName(win.rendererInterface()->graphicsApi()), rhi->backendName());

    std::unique_ptr<QRhiTexture> tex(rhi->newTexture(QRhiTexture::RGBA8, size, 1,
        QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
    if (!tex->create()) return 3;
    std::unique_ptr<QRhiRenderBuffer> ds(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, 1));
    if (!ds->create()) return 3;
    QRhiTextureRenderTargetDescription rtDesc{QRhiColorAttachment(tex.get())};
    rtDesc.setDepthStencilBuffer(ds.get());
    std::unique_ptr<QRhiTextureRenderTarget> rt(rhi->newTextureRenderTarget(rtDesc));
    std::unique_ptr<QRhiRenderPassDescriptor> rp(rt->newCompatibleRenderPassDescriptor());
    rt->setRenderPassDescriptor(rp.get());
    if (!rt->create()) return 3;
    win.setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(rt.get()));

    QImage img;
    for (int i = 0; i < frames; ++i) {
        pump(30);
        rc.polishItems();
        rc.beginFrame();
        rc.sync();
        rc.render();
        QRhiReadbackResult result;
        QRhiResourceUpdateBatch *rub = rhi->nextResourceUpdateBatch();
        rub->readBackTexture(tex.get(), &result);
        rc.commandBuffer()->resourceUpdate(rub);
        rc.endFrame(); // offscreen frame: waits for completion, readback is ready
        QImage frame(reinterpret_cast<const uchar *>(result.data.constData()),
                     result.pixelSize.width(), result.pixelSize.height(),
                     QImage::Format_RGBA8888_Premultiplied);
        img = rhi->isYUpInFramebuffer() ? frame.flipped(Qt::Vertical) : frame.copy();
    }
    QDir().mkpath(QFileInfo(outPath).absolutePath());
    // Convert to straight alpha for PNG; count alpha classes as a sanity check.
    QImage outImg = img.convertToFormat(QImage::Format_ARGB32);
    int transparent = 0, partial = 0, opaque = 0;
    for (int y = 0; y < outImg.height(); ++y) {
        const QRgb *line = reinterpret_cast<const QRgb *>(outImg.constScanLine(y));
        for (int x = 0; x < outImg.width(); ++x) {
            int a = qAlpha(line[x]);
            if (a == 0) ++transparent; else if (a == 255) ++opaque; else ++partial;
        }
    }
    if (!outImg.save(outPath)) { std::fprintf(stderr, "save failed: %s\n", qPrintable(outPath)); return 4; }
    std::printf("render: wrote %s %dx%d alpha: transparent=%d partial=%d opaque=%d\n",
                qPrintable(outPath), outImg.width(), outImg.height(), transparent, partial, opaque);
    delete obj;
    return 0;
}

// ----------------------------------------------------------- --window-test
static UINT g_appbarMsg = 0;
static std::atomic<HWND> g_appbarHwnd{nullptr};

static void appbarRemove()
{
    HWND h = g_appbarHwnd.exchange(nullptr);
    if (!h) return;
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = h;
    SHAppBarMessage(ABM_REMOVE, &abd);
    std::printf("appbar: ABM_REMOVE done\n");
}

struct AppBarGuard {
    ~AppBarGuard() { appbarRemove(); }
};

static BOOL WINAPI ctrlHandler(DWORD) { appbarRemove(); return FALSE; }

static RECT workArea()
{
    RECT r{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &r, 0);
    return r;
}

static QImage captureScreen(const RECT &r)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    void *bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(mem, bmp);
    BitBlt(mem, 0, 0, w, h, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
    QImage img(static_cast<const uchar *>(bits), w, h, QImage::Format_RGB32);
    QImage copy = img.copy();
    SelectObject(mem, old);
    DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return copy;
}

struct Rgb { double r, g, b; };
static Rgb patch(const QImage &img, int cx, int cy)
{
    Rgb s{0, 0, 0};
    int n = 0;
    for (int y = cy - 3; y <= cy + 3; ++y)
        for (int x = cx - 3; x <= cx + 3; ++x) {
            if (x < 0 || y < 0 || x >= img.width() || y >= img.height()) continue;
            QRgb p = img.pixel(x, y);
            s.r += qRed(p); s.g += qGreen(p); s.b += qBlue(p); ++n;
        }
    if (n) { s.r /= n; s.g /= n; s.b /= n; }
    return s;
}
static double dist(Rgb a, Rgb b) { return std::max({std::fabs(a.r - b.r), std::fabs(a.g - b.g), std::fabs(a.b - b.b)}); }

static HWND windowFromPointOtherThread(POINT pt)
{
    HWND result = nullptr;
    std::thread t([&] { result = WindowFromPoint(pt); });
    t.join();
    return GetAncestor(result, GA_ROOT);
}

struct CompositionVerdict { bool q1, q2, q3; };
static CompositionVerdict judge(const char *tag, const QImage &base, const QImage &shot)
{
    int w = shot.width(), cy = shot.height() / 2;
    Rgb b1 = patch(base, int(w * 0.125), cy), c1 = patch(shot, int(w * 0.125), cy);
    Rgb c2 = patch(shot, int(w * 0.375), cy);
    Rgb b3 = patch(base, int(w * 0.625), cy), c3 = patch(shot, int(w * 0.625), cy);
    Rgb e3{b3.r * 0.5, b3.g * 0.5, b3.b * 0.5 + 127.5};
    CompositionVerdict v{dist(b1, c1) <= 16, dist(c2, Rgb{255, 0, 0}) <= 16, dist(c3, e3) <= 24};
    std::printf("%s: Q1 transparent base=(%.0f,%.0f,%.0f) shot=(%.0f,%.0f,%.0f) -> %s\n", tag,
                b1.r, b1.g, b1.b, c1.r, c1.g, c1.b, v.q1 ? "desktop visible" : "NOT see-through");
    std::printf("%s: Q2 opaque red shot=(%.0f,%.0f,%.0f) -> %s\n", tag, c2.r, c2.g, c2.b, v.q2 ? "ok" : "WRONG");
    std::printf("%s: Q3 50%% blue base=(%.0f,%.0f,%.0f) expect=(%.0f,%.0f,%.0f) shot=(%.0f,%.0f,%.0f) -> %s\n", tag,
                b3.r, b3.g, b3.b, e3.r, e3.g, e3.b, c3.r, c3.g, c3.b, v.q3 ? "blended" : "NOT blended");
    return v;
}

static int runWindowTest(const QString &qmlPath, const QString &outDir, int holdMs)
{
    SetConsoleCtrlHandler(ctrlHandler, TRUE);
    // Watchdog: whatever happens, the AppBar is gone and the process exits.
    std::thread([] {
        Sleep(10000);
        std::fprintf(stderr, "watchdog: timeout, removing appbar and exiting\n");
        appbarRemove();
        ExitProcess(9);
    }).detach();

    AppBarGuard guard;
    QElapsedTimer total;
    total.start();
    bool pass = true;
    QDir().mkpath(outDir);
    const QString backendEnv = qEnvironmentVariable("QSG_RHI_BACKEND", "default");

    RECT waBefore = workArea();
    HWND fgBefore = GetForegroundWindow();

    QQuickView view;
    view.setFlags(Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool | Qt::WindowDoesNotAcceptFocus);
    QSurfaceFormat fmt = view.format();
    fmt.setAlphaBufferSize(8);
    view.setFormat(fmt);
    view.setColor(Qt::transparent);
    view.setResizeMode(QQuickView::SizeRootObjectToView);
    QScreen *scr = QGuiApplication::primaryScreen();
    view.setGeometry(QRect(scr->geometry().topLeft(), QSize(400, 40)));
    view.setSource(QUrl::fromLocalFile(QFileInfo(qmlPath).absoluteFilePath()));
    if (view.status() != QQuickView::Ready) { printQmlErrors(view.errors()); return 2; }
    view.create();
    HWND hwnd = reinterpret_cast<HWND>(view.winId());
    LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST);
    RECT wr{};
    GetWindowRect(hwnd, &wr);
    const int physW = wr.right - wr.left, physH = wr.bottom - wr.top;
    std::printf("window: hwnd=%p physical=%dx%d dpr=%.2f exstyle=0x%llx\n", (void *)hwnd, physW, physH,
                view.devicePixelRatio(), (unsigned long long)GetWindowLongPtrW(hwnd, GWL_EXSTYLE));

    // AppBar: reserve physH px at the top of the primary monitor.
    HMONITOR mon = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = hwnd;
    abd.uCallbackMessage = g_appbarMsg = RegisterWindowMessageW(L"DesktopStudio.QmlSpike.AppBar");
    if (!SHAppBarMessage(ABM_NEW, &abd)) { std::fprintf(stderr, "ABM_NEW failed\n"); return 5; }
    g_appbarHwnd = hwnd;
    abd.uEdge = ABE_TOP;
    abd.rc = RECT{mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right, mi.rcMonitor.top + physH};
    SHAppBarMessage(ABM_QUERYPOS, &abd);
    abd.rc.bottom = abd.rc.top + physH;
    SHAppBarMessage(ABM_SETPOS, &abd);
    std::printf("appbar: rect=(%ld,%ld,%ld,%ld)\n", abd.rc.left, abd.rc.top, abd.rc.right, abd.rc.bottom);
    SetWindowPos(hwnd, HWND_TOPMOST, abd.rc.left, abd.rc.top, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE);
    pump(150);
    RECT waAfter = workArea();
    bool waOk = (waAfter.top - waBefore.top) >= physH;
    std::printf("workarea: before top=%ld after top=%ld (delta %ld, want >= %d) -> %s\n", waBefore.top, waAfter.top,
                waAfter.top - waBefore.top, physH, waOk ? "ok" : "FAIL");
    pass &= waOk;

    GetWindowRect(hwnd, &wr);
    // Deterministic backdrop: an opaque green topmost Win32 window right under ours,
    // so the composition check does not depend on whatever the desktop shows.
    WNDCLASSW wc{};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hbrBackground = CreateSolidBrush(RGB(0, 200, 0));
    wc.lpszClassName = L"DesktopStudio.QmlSpike.Backdrop";
    RegisterClassW(&wc);
    HWND backdrop = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, wc.lpszClassName, L"",
                                    WS_POPUP, wr.left, wr.top, physW, physH, nullptr, nullptr, wc.hInstance, nullptr);
    struct BackdropGuard { HWND h; ~BackdropGuard() { if (h) DestroyWindow(h); } } bdGuard{backdrop};
    ShowWindow(backdrop, SW_SHOWNOACTIVATE);
    UpdateWindow(backdrop);
    pump(250);
    QImage base = captureScreen(wr);
    base.save(outDir + "/window-" + backendEnv + "-baseline.png");

    bool swapped = false;
    QObject::connect(&view, &QQuickWindow::frameSwapped, [&] { swapped = true; });
    view.show();
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    pump(holdMs);
    std::printf("window: backend=%s frameSwapped=%d foregroundUnchanged=%d\n",
                apiName(view.rendererInterface()->graphicsApi()), swapped, GetForegroundWindow() == fgBefore);
    QImage shot = captureScreen(wr);
    shot.save(outDir + "/window-" + backendEnv + "-shown.png");
    auto v = judge("compose", base, shot);
    pass &= v.q1 && v.q2 && v.q3;

    const int cy = wr.top + physH / 2;
    POINT q1{wr.left + physW / 8, cy}, q2{wr.left + physW * 3 / 8, cy};
    std::printf("hittest: plain Q1 (alpha 0) -> %s\n", windowFromPointOtherThread(q1) == hwnd ? "window" : "other");

    // Region click-through: SetWindowRgn excluding Q1 (also clips drawing there).
    HRGN rgn = CreateRectRgn(physW / 4, 0, physW, physH);
    SetWindowRgn(hwnd, rgn, TRUE); // system owns rgn now
    pump(150);
    bool rgnQ1 = windowFromPointOtherThread(q1) != hwnd, rgnQ2 = windowFromPointOtherThread(q2) == hwnd;
    QImage shotRgn = captureScreen(wr);
    shotRgn.save(outDir + "/window-" + backendEnv + "-region.png");
    auto vr = judge("region", base, shotRgn);
    std::printf("hittest: SetWindowRgn Q1 passes through=%d, Q2 hits window=%d, drawing ok=%d\n", rgnQ1, rgnQ2,
                vr.q2 && vr.q3);
    SetWindowRgn(hwnd, nullptr, TRUE);

    // Whole-window click-through: Qt::WindowTransparentForInput (WS_EX_LAYERED|WS_EX_TRANSPARENT).
    view.setFlag(Qt::WindowTransparentForInput, true);
    pump(200);
    hwnd = reinterpret_cast<HWND>(view.winId());
    bool tQ2 = windowFromPointOtherThread(q2) != hwnd;
    QImage shotT = captureScreen(wr);
    shotT.save(outDir + "/window-" + backendEnv + "-transparentForInput.png");
    auto vt = judge("inputT", base, shotT);
    std::printf("hittest: WindowTransparentForInput Q2 passes through=%d exstyle=0x%llx drawing ok=%d\n", tQ2,
                (unsigned long long)GetWindowLongPtrW(hwnd, GWL_EXSTYLE), vt.q1 && vt.q2 && vt.q3);

    view.hide();
    appbarRemove();
    pump(100);
    RECT waEnd = workArea();
    bool restored = waEnd.top == waBefore.top;
    std::printf("workarea: restored top=%ld -> %s\n", waEnd.top, restored ? "ok" : "FAIL");
    pass &= restored;
    std::printf("RESULT %s backend=%s elapsed=%lldms\n", pass ? "PASS" : "FAIL", qPrintable(backendEnv), total.elapsed());
    return pass ? 0 : 1;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    QStringList a = app.arguments();
    auto opt = [&](const QString &name, const QString &def) {
        int i = a.indexOf(name);
        return (i >= 0 && i + 1 < a.size()) ? a[i + 1] : def;
    };
    if (a.size() >= 4 && a[1] == "--render") {
        QStringList wh = opt("--size", "800x120").split('x');
        QSize size(wh.value(0).toInt(), wh.value(1).toInt());
        return runRender(a[2], a[3], size, opt("--frames", "3").toInt());
    }
    if (a.size() >= 2 && a[1] == "--window-test") {
        QString qml = opt("--qml", QString::fromUtf8(SPIKE_QML_DIR) + "/probe.qml");
        QString out = opt("--out", QDir::currentPath());
        return runWindowTest(qml, out, opt("--hold", "500").toInt());
    }
    std::fprintf(stderr, "usage: QmlHostSpike --render <qml> <out.png> [--size WxH] | --window-test [--qml f] [--out dir]\n");
    return 64;
}
