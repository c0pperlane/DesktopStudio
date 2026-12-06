#include "layershell.hpp"

#include <qmetaobject.h>

#include "modules/support/stubhost.hpp"

namespace qmlhost::wayland {

// ---- WlrLayershellAttached ----------------------------------------------------------------
WlrLayershellAttached::WlrLayershellAttached(QObject* parent): QObject(parent), target(parent) {
	if (auto* p = this->panelTarget()) {
		QObject::connect(p, &PanelWindowInterface::anchorsChanged, this, &WlrLayershellAttached::anchorsChanged);
		QObject::connect(p, &PanelWindowInterface::marginsChanged, this, &WlrLayershellAttached::marginsChanged);
		QObject::connect(p, &PanelWindowInterface::aboveWindowsChanged, this, &WlrLayershellAttached::aboveWindowsChanged);
		QObject::connect(p, &PanelWindowInterface::focusableChanged, this, &WlrLayershellAttached::focusableChanged);
		QObject::connect(p, &PanelWindowInterface::exclusionModeChanged, this, &WlrLayershellAttached::exclusionModeChanged);
		QObject::connect(p, &PanelWindowInterface::exclusiveZoneChanged, this, &WlrLayershellAttached::exclusiveZoneChanged);
	} else if (!this->hasPanel()) {
		qmlhost::StubHost::warnUnsupported(
		    "Quickshell.Wayland",
		    "WlrLayershell attached to a non-PanelWindow object (values are kept but inert)"
		);
	}
}

bool WlrLayershellAttached::hasPanel() const {
	return this->target && this->target->metaObject()->indexOfProperty("_dsLayer") != -1;
}

PanelWindowInterface* WlrLayershellAttached::panelTarget() const {
	return qobject_cast<PanelWindowInterface*>(this->target.data());
}

WlrLayer::Enum WlrLayershellAttached::layer() const { return this->mLayer; }

void WlrLayershellAttached::setLayer(WlrLayer::Enum layer) {
	if (layer == this->mLayer) return;
	this->mLayer = layer;
	if (this->hasPanel()) this->target->setProperty("_dsLayer", static_cast<int>(layer));
	emit this->layerChanged();
}

QString WlrLayershellAttached::ns() const { return this->mNs; }

void WlrLayershellAttached::setNs(const QString& ns) {
	if (ns == this->mNs) return;
	this->mNs = ns;
	if (this->hasPanel()) this->target->setProperty("_dsNamespace", ns);
	emit this->namespaceChanged();
}

WlrKeyboardFocus::Enum WlrLayershellAttached::keyboardFocus() const { return this->mFocus; }

void WlrLayershellAttached::setKeyboardFocus(WlrKeyboardFocus::Enum focus) {
	if (focus == this->mFocus) return;
	this->mFocus = focus;
	if (this->hasPanel()) this->target->setProperty("_dsKeyboardFocus", static_cast<int>(focus));
	emit this->keyboardFocusChanged();
}

int WlrLayershellAttached::exclusionMode() const {
	return this->target ? this->target->property("exclusionMode").toInt() : 0;
}

void WlrLayershellAttached::setExclusionMode(int mode) {
	if (!this->target) return;
	this->target->setProperty("exclusionMode", mode);
	emit this->exclusionModeChanged();
}

int WlrLayershellAttached::exclusiveZone() const {
	return this->target ? this->target->property("exclusiveZone").toInt() : 0;
}

void WlrLayershellAttached::setExclusiveZone(int zone) {
	if (!this->target) return;
	this->target->setProperty("exclusiveZone", zone);
	emit this->exclusiveZoneChanged();
}

Anchors WlrLayershellAttached::anchors() const {
	if (auto* p = this->panelTarget()) return p->anchors();
	return this->mAnchors;
}

void WlrLayershellAttached::setAnchors(Anchors anchors) {
	if (auto* p = this->panelTarget()) {
		p->setAnchors(anchors);
		return;
	}
	if (this->mAnchors == anchors) return;
	this->mAnchors = anchors;
	emit this->anchorsChanged();
}

Margins WlrLayershellAttached::margins() const {
	if (auto* p = this->panelTarget()) return p->margins();
	return this->mMargins;
}

void WlrLayershellAttached::setMargins(Margins margins) {
	if (auto* p = this->panelTarget()) {
		p->setMargins(margins);
		return;
	}
	if (this->mMargins == margins) return;
	this->mMargins = margins;
	emit this->marginsChanged();
}

bool WlrLayershellAttached::aboveWindows() const {
	if (auto* p = this->panelTarget()) return p->aboveWindows();
	return this->mAboveWindows;
}

void WlrLayershellAttached::setAboveWindows(bool above) {
	if (auto* p = this->panelTarget()) {
		p->setAboveWindows(above);
		return;
	}
	if (this->mAboveWindows == above) return;
	this->mAboveWindows = above;
	emit this->aboveWindowsChanged();
}

bool WlrLayershellAttached::focusable() const {
	if (auto* p = this->panelTarget()) return p->focusable();
	return this->mFocusable;
}

void WlrLayershellAttached::setFocusable(bool focusable) {
	if (auto* p = this->panelTarget()) {
		p->setFocusable(focusable);
		return;
	}
	if (this->mFocusable == focusable) return;
	this->mFocusable = focusable;
	emit this->focusableChanged();
}

// ---- Creatable WlrLayershell --------------------------------------------------------------
WlrLayershell::WlrLayershell(QObject* parent): qmlhost::win::WinPanelInterface(parent) {
	QObject::connect(this, &WinPanelInterface::dsLayerChanged, this, &WlrLayershell::layerChanged);
	QObject::connect(this, &WinPanelInterface::dsNamespaceChanged, this, &WlrLayershell::namespaceChanged);
	QObject::connect(this, &WinPanelInterface::dsKeyboardFocusChanged, this, &WlrLayershell::keyboardFocusChanged);
}

WlrLayer::Enum WlrLayershell::layer() const {
	return static_cast<WlrLayer::Enum>(this->dsLayer());
}

void WlrLayershell::setLayer(WlrLayer::Enum layer) {
	this->setDsLayer(static_cast<int>(layer));
}

QString WlrLayershell::ns() const {
	return this->dsNamespace();
}

void WlrLayershell::setNs(const QString& ns) {
	this->setDsNamespace(ns);
}

WlrKeyboardFocus::Enum WlrLayershell::keyboardFocus() const {
	return static_cast<WlrKeyboardFocus::Enum>(this->dsKeyboardFocus());
}

void WlrLayershell::setKeyboardFocus(WlrKeyboardFocus::Enum focus) {
	this->setDsKeyboardFocus(static_cast<int>(focus));
}

WlrLayershellAttached* WlrLayershell::qmlAttachedProperties(QObject* object) {
	return new WlrLayershellAttached(object);
}

// ---- BackgroundEffect ---------------------------------------------------------------------
void BackgroundEffect::setBlurRegion(QObject* region) {
	if (region == this->mBlurRegion) return;
	this->mBlurRegion = region;
	if (region != nullptr) qmlhost::StubHost::warnUnsupported("Quickshell.Wayland", "BackgroundEffect.blurRegion");
	emit this->blurRegionChanged();
}

BackgroundEffect* BackgroundEffect::qmlAttachedProperties(QObject* object) {
	return new BackgroundEffect(object);
}

} // namespace qmlhost::wayland
