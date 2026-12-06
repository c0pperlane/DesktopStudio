#pragma once
// org.kde.kirigami compat (Desktop Studio QmlHost): the parts of Kirigami that Quickshell
// configs use. end_4's dots-hyprland only uses Kirigami.Icon (AppIcon, waffle FluentIcon,
// WAppIcon, WNotificationAppIcon), so this is Icon plus small Units/Theme singletons.
//
// Icon resolves `source` in this order:
//   - empty                           -> nothing (status Null)
//   - image://<provider>/<id>         -> the engine's image provider ("icon" ids are names, below)
//   - file:/qrc:/absolute/relative path -> the file (SVG rendered at the item size)
//   - an icon name                    -> QIcon theme, then <XDG_DATA_HOME>/icons/**/<name>.svg|png,
//                                        then a Windows exe icon (App Paths / PATH / Start menu
//                                        shortcut with that name)
// then `fallback` the same way, then `placeholder`. Unresolved -> status Error, paints nothing.
// isMask paints the icon's alpha in `color` (symbolic icons).

#include <qcolor.h>
#include <qimage.h>
#include <qqmlintegration.h>
#include <qquickpainteditem.h>
#include <qvariant.h>

namespace qmlhost::kde {

class KirigamiIcon: public QQuickPaintedItem {
	Q_OBJECT;
	QML_NAMED_ELEMENT(Icon);
	Q_PROPERTY(QVariant source READ source WRITE setSource NOTIFY sourceChanged);
	Q_PROPERTY(QString fallback READ fallback WRITE setFallback NOTIFY fallbackChanged);
	Q_PROPERTY(QString placeholder READ placeholder WRITE setPlaceholder NOTIFY placeholderChanged);
	Q_PROPERTY(bool active READ active WRITE setActive NOTIFY activeChanged);
	Q_PROPERTY(bool selected READ selected WRITE setSelected NOTIFY selectedChanged);
	Q_PROPERTY(bool isMask READ isMask WRITE setIsMask NOTIFY isMaskChanged);
	Q_PROPERTY(QColor color READ color WRITE setColor NOTIFY colorChanged);
	Q_PROPERTY(bool roundToIconSize READ roundToIconSize WRITE setRoundToIconSize NOTIFY roundToIconSizeChanged);
	Q_PROPERTY(bool animated READ animated WRITE setAnimated NOTIFY animatedChanged);
	Q_PROPERTY(bool valid READ valid NOTIFY validChanged);
	Q_PROPERTY(Status status READ status NOTIFY statusChanged);
	Q_PROPERTY(qreal paintedWidth READ paintedWidth NOTIFY paintedAreaChanged);
	Q_PROPERTY(qreal paintedHeight READ paintedHeight NOTIFY paintedAreaChanged);

public:
	enum Status { Null, Ready, Loading, Error };
	Q_ENUM(Status);

	explicit KirigamiIcon(QQuickItem* parent = nullptr);

	void paint(QPainter* painter) override;

	[[nodiscard]] QVariant source() const { return this->mSource; }
	void setSource(const QVariant& v);
	[[nodiscard]] QString fallback() const { return this->mFallback; }
	void setFallback(const QString& v);
	[[nodiscard]] QString placeholder() const { return this->mPlaceholder; }
	void setPlaceholder(const QString& v);
	[[nodiscard]] bool active() const { return this->mActive; }
	void setActive(bool v);
	[[nodiscard]] bool selected() const { return this->mSelected; }
	void setSelected(bool v);
	[[nodiscard]] bool isMask() const { return this->mIsMask; }
	void setIsMask(bool v);
	[[nodiscard]] QColor color() const { return this->mColor; }
	void setColor(const QColor& v);
	[[nodiscard]] bool roundToIconSize() const { return this->mRound; }
	void setRoundToIconSize(bool v);
	[[nodiscard]] bool animated() const { return this->mAnimated; }
	void setAnimated(bool v);
	[[nodiscard]] bool valid() const { return this->mStatus == Ready; }
	[[nodiscard]] Status status() const { return this->mStatus; }
	[[nodiscard]] qreal paintedWidth() const { return this->mPainted.width(); }
	[[nodiscard]] qreal paintedHeight() const { return this->mPainted.height(); }

	// Resolves a source (string/url/icon name) to an image at `size` (device pixels); null when
	// unresolved. Exposed for the self-test.
	static QImage resolve(const QVariant& source, const QSize& size, QObject* context);

signals:
	void sourceChanged();
	void fallbackChanged();
	void placeholderChanged();
	void activeChanged();
	void selectedChanged();
	void isMaskChanged();
	void colorChanged();
	void roundToIconSizeChanged();
	void animatedChanged();
	void validChanged();
	void statusChanged();
	void paintedAreaChanged();

protected:
	void geometryChange(const QRectF& newGeometry, const QRectF& oldGeometry) override;
	// Resolves the image on the GUI thread (paint() runs on the render thread).
	void updatePolish() override;
	void itemChange(ItemChange change, const ItemChangeData& value) override;

private:
	void invalidate();
	void setStatus(Status s);

	QVariant mSource;
	QString mFallback = QStringLiteral("unknown");
	QString mPlaceholder;
	bool mActive = false;
	bool mSelected = false;
	bool mIsMask = false;
	QColor mColor;
	bool mRound = true;
	bool mAnimated = false;
	Status mStatus = Null;
	QSizeF mPainted;
	QImage mCache;
	QSize mCacheSize;
	bool mDirty = true;
	qreal mDpr = 1.0;
};

} // namespace qmlhost::kde
