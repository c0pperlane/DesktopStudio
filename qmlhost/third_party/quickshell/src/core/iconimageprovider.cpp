#include "iconimageprovider.hpp"
#include <algorithm>

#include <qcolor.h>
#include <qicon.h>
#include <qimage.h>
#include <qlogging.h>
#include <qpainter.h>
#include <qpixmap.h>
#include <qdir.h>
#include <qfileinfo.h>
#include <qsize.h>
#include <qstring.h>
#include <qurl.h>

#include "dshooks.hpp" // DS-PATCH

QPixmap
IconImageProvider::requestPixmap(const QString& id, QSize* size, const QSize& requestedSize) {
	// DS-PATCH: handle combined ?path=...&/?fallback=... and Windows drive-letter/file:// paths.
	QString iconName = id;
	QString fallbackName;
	QString path;

	if (auto fbIdx = iconName.indexOf("?fallback="); fbIdx != -1) {
		fallbackName = iconName.sliced(fbIdx + 10);
		iconName = iconName.sliced(0, fbIdx);
	}
	if (auto pIdx = iconName.indexOf("?path="); pIdx != -1) {
		path = iconName.sliced(pIdx + 6);
		iconName = iconName.sliced(0, pIdx);
		if (fallbackName.isEmpty()) {
			if (auto fb2 = path.indexOf("?fallback="); fb2 != -1) {
				fallbackName = path.sliced(fb2 + 10);
				path = path.sliced(0, fb2);
			}
		}
		if (path.startsWith("file://", Qt::CaseInsensitive)) path = QUrl(path).toLocalFile();
		if (path.size() >= 3 && path[0] == '/' && path[1].isLetter() && path[2] == ':') path = path.sliced(1);
		const auto leaf = iconName.sliced(iconName.lastIndexOf('/') + 1);
		const bool winAbs = (path.size() >= 2 && path[1] == ':') || path.startsWith('/');
		const QString dirPrefix = winAbs ? QDir::fromNativeSeparators(path) : ('/' + QDir::fromNativeSeparators(path));
		QString candidate = dirPrefix.endsWith('/') ? (dirPrefix + leaf) : (dirPrefix + '/' + leaf);
		if (!QFileInfo::exists(candidate)) {
			for (const char* ext: {".svg", ".png", ".ico"}) {
				if (QFileInfo::exists(candidate + ext)) {
					candidate += ext;
					break;
				}
			}
		}
		path = candidate;
	}

	auto targetSize = requestedSize.isValid() ? requestedSize : QSize(100, 100);
	if (targetSize.width() == 0 || targetSize.height() == 0) targetSize = QSize(2, 2);

	auto icon = QIcon::fromTheme(iconName);
	// DS-PATCH: Windows apps / file paths through the host's icon hook.
	auto hostIcon = [&](const QString& name) {
		QImage image;
		auto& hook = qs::ds::hooks().iconImage;
		if (hook && !name.isEmpty() && hook(name, targetSize.width(), targetSize.height(), &image) && !image.isNull())
			icon = QIcon(QPixmap::fromImage(image));
	};
	if (icon.isNull()) hostIcon(iconName);
	if (icon.isNull() && !fallbackName.isEmpty()) icon = QIcon::fromTheme(fallbackName);
	if (icon.isNull() && !fallbackName.isEmpty()) hostIcon(fallbackName);
	if (icon.isNull() && !path.isEmpty()) icon = QPixmap(path);

	auto pixmap = icon.pixmap(targetSize.width(), targetSize.height());

	if (pixmap.isNull()) {
		qWarning() << "Could not load icon" << id << "at size" << targetSize << "from request";
		pixmap = IconImageProvider::missingPixmap(targetSize);
	}

	if (size != nullptr) *size = pixmap.size();
	return pixmap;
}

QPixmap IconImageProvider::missingPixmap(const QSize& size) {
	auto width = size.width() % 2 == 0 ? size.width() : size.width() + 1;
	auto height = size.height() % 2 == 0 ? size.height() : size.height() + 1;
	width = std::max(width, 2);
	height = std::max(height, 2);

	auto pixmap = QPixmap(width, height);
	pixmap.fill(QColorConstants::Black);
	auto painter = QPainter(&pixmap);

	auto halfWidth = width / 2;
	auto halfHeight = height / 2;
	auto purple = QColor(0xd900d8);
	painter.fillRect(halfWidth, 0, halfWidth, halfHeight, purple);
	painter.fillRect(0, halfHeight, halfWidth, halfHeight, purple);
	return pixmap;
}

QString IconImageProvider::requestString(
    const QString& icon,
    const QString& path,
    const QString& fallback
) {
	auto req = "image://icon/" + icon;

	if (!path.isEmpty()) {
		req += "?path=" + path;
	}

	if (!fallback.isEmpty()) {
		req += "?fallback=" + fallback;
	}

	return req;
}
