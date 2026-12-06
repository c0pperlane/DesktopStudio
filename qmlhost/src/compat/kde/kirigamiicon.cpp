#include "kirigamiicon.hpp"

#include <qdir.h>
#include <qdiriterator.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qicon.h>
#include <qimagereader.h>
#include <qmutex.h>
#include <qpainter.h>
#include <qqmlcontext.h>
#include <qqmlengine.h>
#include <qquickwindow.h>
#include <qsize.h>
#include <qquickimageprovider.h>
#include <qstandardpaths.h>
#include <qurl.h>

#include <windows.h>
// windows.h first
#include <shlobj.h>
#include <shobjidl.h>

#include "../../../third_party/quickshell/src/core/dshooks.hpp"

namespace qmlhost::kde {

namespace {

QImage loadFile(const QString& path, const QSize& size) {
	if (!QFileInfo(path).isFile()) return {};
	QImageReader reader(path);
	auto native = reader.size();
	if (size.isValid() && !size.isEmpty()) {
		if (native.isValid() && !native.isEmpty()) reader.setScaledSize(native.scaled(size, Qt::KeepAspectRatio));
		else reader.setScaledSize(size);
	}
	auto img = reader.read();
	if (img.isNull()) {
		// Formats the reader cannot scale (ico): QIcon picks the best entry.
		auto pm = QIcon(path).pixmap(size.isValid() ? size : QSize(64, 64));
		if (!pm.isNull()) img = pm.toImage();
	}
	return img;
}

QString xdgIconFile(const QString& name) {
	static QMutex mutex;
	static QHash<QString, QString> index;
	static bool built = false;
	QMutexLocker lock(&mutex);
	if (!built) {
		built = true;
		QStringList roots;
		auto data = qEnvironmentVariable("XDG_DATA_HOME");
		if (!data.isEmpty()) roots << data + "/icons";
		auto home = qEnvironmentVariable("HOME");
		if (!home.isEmpty()) roots << home + "/.icons";
		for (const auto& extra: qEnvironmentVariable("QMLHOST_ICON_DIRS").split(';', Qt::SkipEmptyParts)) roots << extra;
		for (const auto& root: roots) {
			QDirIterator it(root, {"*.svg", "*.png"}, QDir::Files, QDirIterator::Subdirectories);
			while (it.hasNext()) {
				auto path = it.next();
				auto base = QFileInfo(path).completeBaseName().toLower();
				// Prefer SVG and larger PNGs (later, deeper hits replace only PNG entries).
				auto old = index.value(base);
				if (old.isEmpty() || (!old.endsWith(".svg") && path.endsWith(".svg"))) index.insert(base, path);
			}
		}
	}
	return index.value(name.toLower());
}

QString regAppPath(const QString& exe) {
	for (auto root: {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
		auto key = QString("SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\%1").arg(exe).toStdWString();
		wchar_t buf[MAX_PATH * 2] {};
		DWORD size = sizeof(buf);
		if (RegGetValueW(root, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) {
			auto p = QString::fromWCharArray(buf).remove('"');
			if (QFileInfo(p).isFile()) return p;
		}
	}
	return {};
}

QString startMenuShortcut(const QString& name) {
	static QMutex mutex;
	static QHash<QString, QString> index;
	static bool built = false;
	QMutexLocker lock(&mutex);
	if (!built) {
		built = true;
		QStringList roots {
		    qEnvironmentVariable("ProgramData") + "/Microsoft/Windows/Start Menu/Programs",
		    qEnvironmentVariable("APPDATA") + "/Microsoft/Windows/Start Menu/Programs",
		};
		for (const auto& root: roots) {
			QDirIterator it(root, {"*.lnk"}, QDir::Files, QDirIterator::Subdirectories);
			while (it.hasNext()) {
				auto path = it.next();
				auto base = QFileInfo(path).completeBaseName().toLower();
				if (!index.contains(base)) index.insert(base, path);
				auto squashed = QString(base).remove(' ');
				if (!index.contains(squashed)) index.insert(squashed, path);
			}
		}
	}
	return index.value(name.toLower());
}

// Windows file (exe/lnk) for a freedesktop-style app icon name, cached.
QString windowsAppFile(const QString& nameIn) {
	static QMutex mutex;
	static QHash<QString, QString> cache;
	{
		QMutexLocker lock(&mutex);
		if (auto it = cache.constFind(nameIn); it != cache.constEnd()) return *it;
	}
	QStringList names {nameIn};
	// org.mozilla.firefox -> firefox; visual-studio-code -> code; foo-bar -> foo bar
	if (nameIn.contains('.')) names << nameIn.section('.', -1);
	if (nameIn.contains('-')) names << QString(nameIn).replace('-', ' ') << nameIn.section('-', -1);
	static const QHash<QString, QString> aliases {
	    {"visual-studio-code", "code"}, {"code-oss", "code"}, {"vscodium", "code"},
	    {"google-chrome", "chrome"}, {"chromium", "chrome"}, {"microsoft-edge", "msedge"},
	    {"org.gnome.nautilus", "explorer"}, {"nautilus", "explorer"}, {"dolphin", "explorer"},
	    {"org.kde.dolphin", "explorer"}, {"thunar", "explorer"}, {"kitty", "WindowsTerminal"},
	    {"foot", "WindowsTerminal"}, {"org.wezfurlong.wezterm", "wezterm-gui"},
	    {"utilities-terminal", "WindowsTerminal"}, {"terminal", "WindowsTerminal"},
	    {"spotify-client", "spotify"}, {"com.spotify.client", "spotify"},
	};
	if (auto a = aliases.value(nameIn.toLower()); !a.isEmpty()) names.prepend(a);

	QString found;
	for (const auto& n: names) {
		auto exe = n.endsWith(".exe", Qt::CaseInsensitive) ? n : n + ".exe";
		found = regAppPath(exe);
		if (found.isEmpty()) {
			for (const auto& dir: qEnvironmentVariable("PATH").split(';', Qt::SkipEmptyParts)) {
				auto c = QDir(dir).filePath(exe);
				if (QFileInfo(c).isFile()) {
					found = c;
					break;
				}
			}
		}
		if (found.isEmpty()) found = startMenuShortcut(n);
		if (!found.isEmpty()) break;
	}
	QMutexLocker lock(&mutex);
	cache.insert(nameIn, found);
	return found;
}

QImage shellImage(const QString& path, const QSize& size) {
	auto hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
	auto uninit = SUCCEEDED(hr);
	QImage img;
	IShellItemImageFactory* factory = nullptr;
	auto wpath = QDir::toNativeSeparators(path).toStdWString();
	if (SUCCEEDED(SHCreateItemFromParsingName(wpath.c_str(), nullptr, IID_PPV_ARGS(&factory)))) {
		HBITMAP bmp = nullptr;
		SIZE sz {std::max(16, size.width()), std::max(16, size.height())};
		if (SUCCEEDED(factory->GetImage(sz, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &bmp)) && bmp) {
			DIBSECTION ds {};
			if (GetObjectW(bmp, sizeof(ds), &ds) == sizeof(ds) && ds.dsBm.bmBits && ds.dsBm.bmBitsPixel == 32) {
				int w = ds.dsBm.bmWidth;
				int h = std::abs(ds.dsBm.bmHeight);
				QImage raw(static_cast<const uchar*>(ds.dsBm.bmBits), w, h, ds.dsBm.bmWidthBytes, QImage::Format_ARGB32_Premultiplied);
				img = (ds.dsBmih.biHeight > 0) ? raw.flipped(Qt::Vertical) : raw.copy();
			} else {
				img = QImage::fromHBITMAP(bmp);
				if (!img.isNull()) img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
			}
			DeleteObject(bmp);
		}
		factory->Release();
	}
	if (uninit) CoUninitialize();
	if (!img.isNull() && size.isValid()) img = img.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
	return img;
}

QString urlToLocal(const QString& s);

QImage resolveName(const QString& nameIn, const QSize& size) {
	if (nameIn.isEmpty()) return {};
	auto name = urlToLocal(nameIn);
	if ((name.contains('/') || name.contains('\\')) && QFileInfo(name).isFile()) {
		return loadFile(name, size);
	}
	if (QIcon::hasThemeIcon(name)) {
		auto pm = QIcon::fromTheme(name).pixmap(size);
		if (!pm.isNull()) return pm.toImage();
	}
	if (auto f = xdgIconFile(name); !f.isEmpty()) return loadFile(f, size);
	// Windows apps by id / exe name (host app catalog, see src/host/appcatalog.cpp).
	if (const auto& hook = qs::ds::hooks().iconImage; hook) {
		QImage img;
		auto s = size.isValid() ? size : QSize(64, 64);
		if (hook(name, s.width(), s.height(), &img) && !img.isNull()) return img;
	}
	if (auto f = windowsAppFile(name); !f.isEmpty()) return shellImage(f, size);
	return {};
}

QString urlToLocal(const QString& s) {
	if (s.startsWith("file:", Qt::CaseInsensitive)) return QUrl(s).toLocalFile();
	if (s.startsWith("qrc:", Qt::CaseInsensitive)) return ":" + QUrl(s).path();
	return s;
}

} // namespace

QImage KirigamiIcon::resolve(const QVariant& source, const QSize& size, QObject* context) {
	if (!source.isValid() || source.isNull()) return {};
	if (source.metaType() == QMetaType::fromType<QIcon>()) {
		auto pm = source.value<QIcon>().pixmap(size);
		return pm.isNull() ? QImage() : pm.toImage();
	}
	if (source.metaType() == QMetaType::fromType<QImage>()) return source.value<QImage>();
	auto s = source.metaType() == QMetaType::fromType<QUrl>() ? source.toUrl().toString() : source.toString();
	s = s.trimmed();
	if (s.isEmpty()) return {};

	if (s.startsWith("image://")) {
		auto rest = s.mid(8);
		auto slash = rest.indexOf('/');
		auto provider = rest.left(slash);
		auto id = slash < 0 ? QString() : rest.mid(slash + 1);
		if (provider == "icon") {
			// Quickshell's icon provider: <name>[?fallback=<name>|?path=<dir>]
			auto name = id.section('?', 0, 0);
			auto img = resolveName(name, size);
			if (img.isNull() && id.contains("?fallback=")) img = resolveName(id.section("?fallback=", 1), size);
			if (!img.isNull()) return img;
		}
		auto* engine = context ? qmlEngine(context) : nullptr;
		auto* base = engine ? engine->imageProvider(provider) : nullptr;
		if (auto* p = dynamic_cast<QQuickImageProvider*>(base)) {
			QSize actual;
			switch (p->imageType()) {
			case QQmlImageProviderBase::Image: return p->requestImage(id, &actual, size);
			case QQmlImageProviderBase::Pixmap: return p->requestPixmap(id, &actual, size).toImage();
			default: break;
			}
		}
		return {};
	}
	if (s.startsWith("http:") || s.startsWith("https:")) return {};

	auto local = urlToLocal(s);
	if (local.contains('/') || local.contains('\\') || local.startsWith(':')) {
		if (QFileInfo(local).isRelative() && !local.startsWith(':') && context) {
			if (auto* ctx = qmlContext(context)) local = ctx->resolvedUrl(QUrl(local)).toLocalFile();
		}
		return loadFile(local, size);
	}
	// A bare file name with an image extension next to the QML file is still a path.
	if (local.endsWith(".svg") || local.endsWith(".png")) {
		if (auto* ctx = context ? qmlContext(context) : nullptr) {
			auto img = loadFile(ctx->resolvedUrl(QUrl(local)).toLocalFile(), size);
			if (!img.isNull()) return img;
		}
	}
	return resolveName(local, size);
}

KirigamiIcon::KirigamiIcon(QQuickItem* parent): QQuickPaintedItem(parent) {
	this->setImplicitSize(32, 32);
	this->setAntialiasing(true);
	this->setMipmap(true);
}

void KirigamiIcon::invalidate() {
	this->mDirty = true;
	this->polish();
}

void KirigamiIcon::setStatus(Status s) {
	if (this->mStatus == s) return;
	auto wasValid = this->valid();
	this->mStatus = s;
	emit this->statusChanged();
	if (wasValid != this->valid()) emit this->validChanged();
}

void KirigamiIcon::geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) {
	QQuickPaintedItem::geometryChange(newGeometry, oldGeometry);
	if (newGeometry.size() != oldGeometry.size()) this->invalidate();
}

void KirigamiIcon::itemChange(ItemChange change, const ItemChangeData& value) {
	QQuickPaintedItem::itemChange(change, value);
	if (change == ItemSceneChange || change == ItemDevicePixelRatioHasChanged) this->invalidate();
}

void KirigamiIcon::updatePolish() {
	QQuickPaintedItem::updatePolish();
	auto dpr = this->window() ? this->window()->effectiveDevicePixelRatio() : 1.0;
	auto target = QSize(qMax(1, qRound(this->width() * dpr)), qMax(1, qRound(this->height() * dpr)));
	if (!this->mDirty && this->mCacheSize == target) return;
	this->mDirty = false;
	this->mCacheSize = target;
	this->mDpr = dpr;
	auto img = resolve(this->mSource, target, this);
	if (img.isNull() && !this->mFallback.isEmpty()) img = resolve(this->mFallback, target, this);
	if (img.isNull() && !this->mPlaceholder.isEmpty()) img = resolve(this->mPlaceholder, target, this);
	auto empty = (!this->mSource.isValid() || this->mSource.toString().isEmpty());
	if (!img.isNull()) {
		img = img.convertToFormat(QImage::Format_ARGB32_Premultiplied);
		if (img.size() != target && !img.isNull()) img = img.scaled(target, Qt::KeepAspectRatio, Qt::SmoothTransformation);
		if (this->mIsMask && this->mColor.isValid()) {
			QPainter p(&img);
			p.setCompositionMode(QPainter::CompositionMode_SourceIn);
			p.fillRect(img.rect(), this->mColor);
		}
	}
	this->mCache = img;
	this->update();
	this->setStatus(!img.isNull() ? Ready : (empty ? Null : Error));
	auto painted = img.isNull() ? QSizeF() : QSizeF(img.size().width() / dpr, img.size().height() / dpr);
	if (painted != this->mPainted) {
		this->mPainted = painted;
		emit this->paintedAreaChanged();
	}
}

// Render thread (GUI thread blocked): only draws the image prepared in updatePolish().
void KirigamiIcon::paint(QPainter* painter) {
	if (this->mCache.isNull()) return;
	auto dpr = this->mDpr > 0 ? this->mDpr : 1.0;
	auto logical = QSizeF(this->mCache.width() / dpr, this->mCache.height() / dpr);
	QRectF rect((this->width() - logical.width()) / 2, (this->height() - logical.height()) / 2, logical.width(), logical.height());
	painter->setRenderHint(QPainter::SmoothPixmapTransform);
	painter->drawImage(rect, this->mCache);
}

#define KIRIGAMI_SETTER(Setter, member, Type, sig)                                               \
	void KirigamiIcon::Setter(Type v) {                                                          \
		if (this->member == v) return;                                                           \
		this->member = v;                                                                        \
		emit this->sig();                                                                        \
		this->invalidate();                                                                      \
	}

KIRIGAMI_SETTER(setSource, mSource, const QVariant&, sourceChanged)
KIRIGAMI_SETTER(setFallback, mFallback, const QString&, fallbackChanged)
KIRIGAMI_SETTER(setPlaceholder, mPlaceholder, const QString&, placeholderChanged)
KIRIGAMI_SETTER(setActive, mActive, bool, activeChanged)
KIRIGAMI_SETTER(setSelected, mSelected, bool, selectedChanged)
KIRIGAMI_SETTER(setIsMask, mIsMask, bool, isMaskChanged)
KIRIGAMI_SETTER(setColor, mColor, const QColor&, colorChanged)
KIRIGAMI_SETTER(setRoundToIconSize, mRound, bool, roundToIconSizeChanged)
KIRIGAMI_SETTER(setAnimated, mAnimated, bool, animatedChanged)

} // namespace qmlhost::kde
