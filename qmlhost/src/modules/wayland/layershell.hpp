#pragma once
// Quickshell.Wayland on Windows: WlrLayershell (both creatable PanelWindow subclass and attached
// object), WlrLayer, WlrKeyboardFocus, BackgroundEffect.

#include <qobject.h>
#include <qpointer.h>
#include <qqmlintegration.h>
#include <qstring.h>
#include <qvariant.h>

#include "win/panelwindow.hpp"

namespace qmlhost::wayland {

namespace WlrLayer { // NOLINT
Q_NAMESPACE;
QML_ELEMENT;
enum Enum : quint8 { Background = 0, Bottom = 1, Top = 2, Overlay = 3 };
Q_ENUM_NS(Enum);
} // namespace WlrLayer

namespace WlrKeyboardFocus { // NOLINT
Q_NAMESPACE;
QML_ELEMENT;
enum Enum : quint8 { None = 0, Exclusive = 1, OnDemand = 2 };
Q_ENUM_NS(Enum);
} // namespace WlrKeyboardFocus

class WlrLayershellAttached: public QObject {
	Q_OBJECT;
	QML_ANONYMOUS;
	Q_PROPERTY(qmlhost::wayland::WlrLayer::Enum layer READ layer WRITE setLayer NOTIFY layerChanged);
	Q_PROPERTY(QString namespace READ ns WRITE setNs NOTIFY namespaceChanged);
	Q_PROPERTY(qmlhost::wayland::WlrKeyboardFocus::Enum keyboardFocus READ keyboardFocus WRITE setKeyboardFocus NOTIFY keyboardFocusChanged);
	Q_PROPERTY(int exclusionMode READ exclusionMode WRITE setExclusionMode NOTIFY exclusionModeChanged);
	Q_PROPERTY(int exclusiveZone READ exclusiveZone WRITE setExclusiveZone NOTIFY exclusiveZoneChanged);
	Q_PROPERTY(Anchors anchors READ anchors WRITE setAnchors NOTIFY anchorsChanged);
	Q_PROPERTY(Margins margins READ margins WRITE setMargins NOTIFY marginsChanged);
	Q_PROPERTY(bool aboveWindows READ aboveWindows WRITE setAboveWindows NOTIFY aboveWindowsChanged);
	Q_PROPERTY(bool focusable READ focusable WRITE setFocusable NOTIFY focusableChanged);

public:
	explicit WlrLayershellAttached(QObject* parent = nullptr);

	[[nodiscard]] WlrLayer::Enum layer() const;
	void setLayer(WlrLayer::Enum layer);
	[[nodiscard]] QString ns() const;
	void setNs(const QString& ns);
	[[nodiscard]] WlrKeyboardFocus::Enum keyboardFocus() const;
	void setKeyboardFocus(WlrKeyboardFocus::Enum focus);
	[[nodiscard]] int exclusionMode() const;
	void setExclusionMode(int mode);
	[[nodiscard]] int exclusiveZone() const;
	void setExclusiveZone(int zone);
	[[nodiscard]] Anchors anchors() const;
	void setAnchors(Anchors anchors);
	[[nodiscard]] Margins margins() const;
	void setMargins(Margins margins);
	[[nodiscard]] bool aboveWindows() const;
	void setAboveWindows(bool above);
	[[nodiscard]] bool focusable() const;
	void setFocusable(bool focusable);

signals:
	void layerChanged();
	void namespaceChanged();
	void keyboardFocusChanged();
	void exclusionModeChanged();
	void exclusiveZoneChanged();
	void anchorsChanged();
	void marginsChanged();
	void aboveWindowsChanged();
	void focusableChanged();

private:
	[[nodiscard]] bool hasPanel() const;
	[[nodiscard]] PanelWindowInterface* panelTarget() const;
	QPointer<QObject> target;
	WlrLayer::Enum mLayer = WlrLayer::Top;
	QString mNs = QStringLiteral("quickshell");
	WlrKeyboardFocus::Enum mFocus = WlrKeyboardFocus::None;
	Anchors mAnchors;
	Margins mMargins;
	bool mAboveWindows = true;
	bool mFocusable = false;
};

// Creatable WlrLayershell window (inherits WinPanelInterface -> PanelWindowInterface) AND attachable.
class WlrLayershell: public qmlhost::win::WinPanelInterface {
	Q_OBJECT;
	QML_ELEMENT;
	QML_ATTACHED(WlrLayershellAttached);
	Q_PROPERTY(qmlhost::wayland::WlrLayer::Enum layer READ layer WRITE setLayer NOTIFY layerChanged);
	Q_PROPERTY(QString namespace READ ns WRITE setNs NOTIFY namespaceChanged);
	Q_PROPERTY(qmlhost::wayland::WlrKeyboardFocus::Enum keyboardFocus READ keyboardFocus WRITE setKeyboardFocus NOTIFY keyboardFocusChanged);

public:
	explicit WlrLayershell(QObject* parent = nullptr);

	[[nodiscard]] WlrLayer::Enum layer() const;
	void setLayer(WlrLayer::Enum layer);
	[[nodiscard]] QString ns() const;
	void setNs(const QString& ns);
	[[nodiscard]] WlrKeyboardFocus::Enum keyboardFocus() const;
	void setKeyboardFocus(WlrKeyboardFocus::Enum focus);

	static WlrLayershellAttached* qmlAttachedProperties(QObject* object);

signals:
	void layerChanged();
	void namespaceChanged();
	void keyboardFocusChanged();
};

// BackgroundEffect.blurRegion etc. (compositor blur): accepted, inert on Windows.
class BackgroundEffect: public QObject {
	Q_OBJECT;
	QML_ELEMENT;
	QML_UNCREATABLE("BackgroundEffect is an attached object.");
	QML_ATTACHED(BackgroundEffect);
	Q_PROPERTY(QObject* blurRegion READ blurRegion WRITE setBlurRegion NOTIFY blurRegionChanged);

public:
	explicit BackgroundEffect(QObject* parent = nullptr): QObject(parent) {}
	[[nodiscard]] QObject* blurRegion() const { return this->mBlurRegion; }
	void setBlurRegion(QObject* region);
	static BackgroundEffect* qmlAttachedProperties(QObject* object);

signals:
	void blurRegionChanged();

private:
	QPointer<QObject> mBlurRegion;
};

} // namespace qmlhost::wayland
