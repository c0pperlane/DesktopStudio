#include "popupanchor.hpp"
#include <algorithm>

#include <qcontainerfwd.h>
#include <qguiapplication.h>
#include <qlogging.h>
#include <qobject.h>
#include <qquickitem.h>
#include <qscreen.h>
#include <qsize.h>
#include <qtmetamacros.h>
#include <qvectornd.h>
#include <qwindow.h>

#include "../window/proxywindow.hpp"
#include "types.hpp"

bool PopupAnchorState::operator==(const PopupAnchorState& other) const {
	return this->rect == other.rect && this->edges == other.edges && this->gravity == other.gravity
	    && this->adjustment == other.adjustment && this->anchorpoint == other.anchorpoint
	    && this->size == other.size;
}

bool PopupAnchor::isDirty() const {
	return !this->lastState.has_value() || this->state != this->lastState.value();
}

void PopupAnchor::markClean() { this->lastState = this->state; }
void PopupAnchor::markDirty() { this->lastState.reset(); }

QWindow* PopupAnchor::backingWindow() const {
	return this->bProxyWindow ? this->bProxyWindow->backingWindow() : nullptr;
}

void PopupAnchor::setWindowInternal(QObject* window) {
	if (window == this->mWindow) return;

	if (this->mWindow) {
		QObject::disconnect(this->mWindow, nullptr, this, nullptr);
		QObject::disconnect(this->bProxyWindow, nullptr, this, nullptr);
	}

	if (window) {
		if (auto* proxy = ProxyWindowBase::forObject(window)) {
			this->bProxyWindow = proxy;
		} else {
			qWarning() << "Tried to set popup anchor window to" << window
			           << "which is not a quickshell window.";
			goto setnull;
		}

		this->mWindow = window;

		QObject::connect(this->mWindow, &QObject::destroyed, this, &PopupAnchor::onWindowDestroyed);

		QObject::connect(
		    this->bProxyWindow,
		    &ProxyWindowBase::backerVisibilityChanged,
		    this,
		    &PopupAnchor::backingWindowVisibilityChanged
		);

		emit this->windowChanged();
		emit this->backingWindowVisibilityChanged();

		return;
	}

setnull:
	if (this->mWindow) {
		this->mWindow = nullptr;
		this->bProxyWindow = nullptr;

		emit this->windowChanged();
		emit this->backingWindowVisibilityChanged();
	}
}

void PopupAnchor::setWindow(QObject* window) {
	this->setItem(nullptr);
	this->setWindowInternal(window);
}

void PopupAnchor::setItem(QQuickItem* item) {
	if (item == this->mItem) return;

	if (this->mItem) {
		QObject::disconnect(this->mItem, nullptr, this, nullptr);
	}

	this->mItem = item;
	this->onItemWindowChanged();

	if (item) {
		QObject::connect(item, &QObject::destroyed, this, &PopupAnchor::onItemDestroyed);
		QObject::connect(item, &QQuickItem::windowChanged, this, &PopupAnchor::onItemWindowChanged);
	}

	emit this->itemChanged();
}

void PopupAnchor::onWindowDestroyed() {
	this->mWindow = nullptr;
	this->bProxyWindow = nullptr;
	emit this->windowChanged();
	emit this->backingWindowVisibilityChanged();
}

void PopupAnchor::onItemDestroyed() {
	this->mItem = nullptr;
	emit this->itemChanged();
	this->setWindowInternal(nullptr);
}

void PopupAnchor::onItemWindowChanged() {
	if (auto* window = qobject_cast<ProxiedWindow*>(this->mItem ? this->mItem->window() : nullptr)) {
		this->setWindowInternal(window->proxy());
	} else {
		this->setWindowInternal(nullptr);
	}
}

void PopupAnchor::setRect(Box rect) {
	if (rect.w <= 0) rect.w = 1;
	if (rect.h <= 0) rect.h = 1;
	if (rect == this->mUserRect) return;

	this->mUserRect = rect;
	emit this->rectChanged();

	this->setWindowRect(rect.qrect().marginsRemoved(this->mMargins.qmargins()));
}

void PopupAnchor::setMargins(Margins margins) {
	if (margins == this->mMargins) return;

	this->mMargins = margins;
	emit this->marginsChanged();

	this->setWindowRect(this->mUserRect.qrect().marginsRemoved(margins.qmargins()));
}

void PopupAnchor::setWindowRect(QRect rect) {
	if (rect.width() <= 0) rect.setWidth(1);
	if (rect.height() <= 0) rect.setHeight(1);
	if (rect == this->state.rect) return;

	this->state.rect = rect;
	emit this->windowRectChanged();
}

void PopupAnchor::resetRect() { this->mUserRect = Box(); }

void PopupAnchor::setEdges(Edges::Flags edges) {
	if (edges == this->state.edges) return;

	if (Edges::isOpposing(edges)) {
		qWarning() << "Cannot set opposing edges for anchor edges. Tried to set" << edges;
		return;
	}

	this->state.edges = edges;
	emit this->edgesChanged();
}

void PopupAnchor::setGravity(Edges::Flags gravity) {
	if (gravity == this->state.gravity) return;

	if (Edges::isOpposing(gravity)) {
		qWarning() << "Cannot set opposing edges for anchor gravity. Tried to set" << gravity;
		return;
	}

	this->state.gravity = gravity;
	emit this->gravityChanged();
}

void PopupAnchor::setAdjustment(PopupAdjustment::Flags adjustment) {
	if (adjustment == this->state.adjustment) return;
	this->state.adjustment = adjustment;
	emit this->adjustmentChanged();
}

void PopupAnchor::updatePlacement(const QPoint& anchorpoint, const QSize& size) {
	this->state.anchorpoint = anchorpoint;
	this->state.size = size;
}

void PopupAnchor::updateAnchor() {
	if (this->mItem && this->bProxyWindow) {
		auto baseRect =
		    this->mUserRect.isEmpty() ? this->mItem->boundingRect() : this->mUserRect.qrect();

		auto rect = this->bProxyWindow->contentItem()->mapFromItem(
		    this->mItem,
		    baseRect.marginsRemoved(this->mMargins.qmargins())
		);

		if (rect.width() < 1) rect.setWidth(1);
		if (rect.height() < 1) rect.setHeight(1);

		this->setWindowRect(rect.toRect());
	}

	emit this->anchoring();
}

static PopupPositioner* POSITIONER = nullptr; // NOLINT

QRect computePopupRepositionGeometry(
    const QRect& screenGeometry,
    const QRect& anchorRectGeometry,
    const QSize& windowSize,
    Edges::Flags anchorEdges,
    Edges::Flags anchorGravity,
    PopupAdjustment::Flags adjustment
) {
	int width = windowSize.width();
	int height = windowSize.height();

	const auto anchorX = anchorEdges.testFlag(Edges::Left)  ? anchorRectGeometry.left()
	                   : anchorEdges.testFlag(Edges::Right) ? anchorRectGeometry.right()
	                                                        : anchorRectGeometry.center().x();

	const auto anchorY = anchorEdges.testFlag(Edges::Top)    ? anchorRectGeometry.top()
	                   : anchorEdges.testFlag(Edges::Bottom) ? anchorRectGeometry.bottom()
	                                                         : anchorRectGeometry.center().y();

	auto calcEffectiveX = [&](Edges::Flags gravity, int ax) {
		const auto ex = gravity.testFlag(Edges::Left)  ? ax - windowSize.width()
		              : gravity.testFlag(Edges::Right) ? ax - 1
		                                               : ax - windowSize.width() / 2;
		return ex + 1;
	};

	auto calcEffectiveY = [&](Edges::Flags gravity, int ay) {
		const auto ey = gravity.testFlag(Edges::Top)    ? ay - windowSize.height()
		              : gravity.testFlag(Edges::Bottom) ? ay - 1
		                                                : ay - windowSize.height() / 2;
		return ey + 1;
	};

	auto effectiveX = calcEffectiveX(anchorGravity, anchorX);
	auto effectiveY = calcEffectiveY(anchorGravity, anchorY);

	if (screenGeometry.width() > 0 && screenGeometry.height() > 0) {
		const qint64 screenLeft = screenGeometry.x();
		const qint64 screenTop = screenGeometry.y();
		const qint64 screenRight = screenLeft + screenGeometry.width();
		const qint64 screenBottom = screenTop + screenGeometry.height();

		auto calcRemainingWidth = [&](int ex) {
			qint64 x = ex;
			qint64 w = windowSize.width();
			if (x < screenLeft) {
				w -= screenLeft - x;
				x = screenLeft;
			}
			if (x + w > screenRight) {
				w = screenRight - x;
			}
			return QPair<int, qint64>(static_cast<int>(x), w);
		};

		auto calcRemainingHeight = [&](int ey) {
			qint64 y = ey;
			qint64 h = windowSize.height();
			if (y < screenTop) {
				h -= screenTop - y;
				y = screenTop;
			}
			if (y + h > screenBottom) {
				h = screenBottom - y;
			}
			return QPair<int, qint64>(static_cast<int>(y), h);
		};

		if (adjustment.testFlag(PopupAdjustment::FlipX)) {
			const bool flip =
			    (anchorGravity.testFlag(Edges::Left) && effectiveX < screenLeft)
			    || (anchorGravity.testFlag(Edges::Right)
			        && static_cast<qint64>(effectiveX) + windowSize.width() > screenRight);

			if (flip) {
				auto newAnchorGravity = anchorGravity ^ (Edges::Left | Edges::Right);

				auto newAnchorX = anchorEdges.testFlags(Edges::Left)  ? anchorRectGeometry.right()
				                : anchorEdges.testFlags(Edges::Right) ? anchorRectGeometry.left()
				                                                      : anchorX;

				auto newEffectiveX = calcEffectiveX(newAnchorGravity, newAnchorX);

				// TODO IN HL: pick constraint monitor based on anchor rect position in window

				// if the available width when flipped is more than the available width without flipping then flip
				if (calcRemainingWidth(newEffectiveX).second > calcRemainingWidth(effectiveX).second) {
					anchorGravity = newAnchorGravity;
					effectiveX = newEffectiveX;
				}
			}
		}

		if (adjustment.testFlag(PopupAdjustment::FlipY)) {
			const bool flip =
			    (anchorGravity.testFlag(Edges::Top) && effectiveY < screenTop)
			    || (anchorGravity.testFlag(Edges::Bottom)
			        && static_cast<qint64>(effectiveY) + windowSize.height() > screenBottom);

			if (flip) {
				auto newAnchorGravity = anchorGravity ^ (Edges::Top | Edges::Bottom);

				auto newAnchorY = anchorEdges.testFlags(Edges::Top)    ? anchorRectGeometry.bottom()
				                : anchorEdges.testFlags(Edges::Bottom) ? anchorRectGeometry.top()
				                                                       : anchorY;

				auto newEffectiveY = calcEffectiveY(newAnchorGravity, newAnchorY);

				// if the available height when flipped is more than the available height without flipping then flip
				if (calcRemainingHeight(newEffectiveY).second > calcRemainingHeight(effectiveY).second) {
					effectiveY = newEffectiveY;
				}
			}
		}

		// Slide order is important for the case where the window is too large to fit on screen.
		if (adjustment.testFlag(PopupAdjustment::SlideX)) {
			if (static_cast<qint64>(effectiveX) + windowSize.width() > screenRight) {
				effectiveX = static_cast<int>(screenRight - windowSize.width());
			}

			effectiveX = std::max(effectiveX, static_cast<int>(screenLeft));
		}

		if (adjustment.testFlag(PopupAdjustment::SlideY)) {
			if (static_cast<qint64>(effectiveY) + windowSize.height() > screenBottom) {
				effectiveY = static_cast<int>(screenBottom - windowSize.height());
			}

			effectiveY = std::max(effectiveY, static_cast<int>(screenTop));
		}

		if (adjustment.testFlag(PopupAdjustment::ResizeX)) {
			auto [newX, newWidth] = calcRemainingWidth(effectiveX);
			effectiveX = newX;
			width = static_cast<int>(std::max<qint64>(1, newWidth));
		}

		if (adjustment.testFlag(PopupAdjustment::ResizeY)) {
			auto [newY, newHeight] = calcRemainingHeight(effectiveY);
			effectiveY = newY;
			height = static_cast<int>(std::max<qint64>(1, newHeight));
		}
	}

	return {effectiveX, effectiveY, std::max(1, width), std::max(1, height)};
}

void PopupPositioner::reposition(PopupAnchor* anchor, QWindow* window, bool onlyIfDirty) {
	auto* parentWindow = window->transientParent();
	if (!parentWindow) {
		qFatal() << "Cannot reposition popup that does not have a transient parent.";
	}

	auto parentGeometry = parentWindow->geometry();
	auto windowGeometry = window->geometry();

	anchor->updateAnchor();
	anchor->updatePlacement(parentGeometry.topLeft(), windowGeometry.size());

	if (onlyIfDirty && !anchor->isDirty()) return;
	anchor->markClean();

	auto* screen = parentWindow->screen();
	if (!screen) screen = QGuiApplication::primaryScreen();
	const auto screenGeometry = screen ? screen->geometry() : QRect();
	const auto anchorRectGeometry = anchor->windowRect().translated(parentGeometry.topLeft());

	window->setGeometry(computePopupRepositionGeometry(
	    screenGeometry,
	    anchorRectGeometry,
	    windowGeometry.size(),
	    anchor->edges(),
	    anchor->gravity(),
	    anchor->adjustment()
	));
}

bool PopupPositioner::shouldRepositionOnMove() const { return true; }

PopupPositioner* PopupPositioner::instance() {
	if (POSITIONER == nullptr) {
		POSITIONER = new PopupPositioner();
	}

	return POSITIONER;
}

void PopupPositioner::setInstance(PopupPositioner* instance) {
	delete POSITIONER;
	POSITIONER = instance;
}
