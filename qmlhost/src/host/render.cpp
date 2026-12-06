// --render: composite every window that wants to be visible onto one transparent canvas the size
// of the fake screen. Windows are never shown (dshooks setWindowVisible); each is grabbed with
// QQuickWindow::grabWindow(), which renders unexposed windows offscreen through a temporary RHI.
// Order: WlrLayer Background < Bottom < normal windows < Top < Overlay (win/panelwindow.cpp
// renderLayerOf), then creation order.
#include <algorithm>

#include <qdir.h>
#include <qfileinfo.h>
#include <qguiapplication.h>
#include <qbrush.h>
#include <qcolor.h>
#include <qimage.h>
#include <qquickitem.h>
#include <qcoreapplication.h>
#include <qhash.h>
#include <qevent.h>
#include <qpainter.h>
#include <qquickwindow.h>

#include "core/generation.hpp"
#include "hostcommon.hpp"
#include "io/ipchandler.hpp"
#include "launch.hpp"
#include "win/panelwindow.hpp"

namespace qmlhost {

namespace {

// --background: "#rrggbb[aa]" / any QColor name, "gradient:#top,#bottom[,#third...]" (vertical),
// or an image file (scaled to cover the canvas, centred, like a wallpaper).
bool paintBackground(QPainter& painter, const QSize& size, const QString& spec) {
	if (spec.isEmpty() || spec == "transparent") return true;
	QRect rect(QPoint(0, 0), size);
	if (spec.startsWith("gradient:", Qt::CaseInsensitive)) {
		auto stops = spec.mid(9).split(',', Qt::SkipEmptyParts);
		if (stops.size() < 2) return false;
		QLinearGradient g(rect.topLeft(), QPointF(rect.width() * 0.35, rect.height()));
		for (int i = 0; i < stops.size(); i++) {
			QColor c(stops[i].trimmed());
			if (!c.isValid()) return false;
			g.setColorAt(static_cast<double>(i) / (stops.size() - 1), c);
		}
		painter.fillRect(rect, g);
		return true;
	}
	if (QColor::isValidColorName(spec)) {
		painter.fillRect(rect, QColor::fromString(spec));
		return true;
	}
	QImage image(spec);
	if (image.isNull()) return false;
	auto scaled = image.scaled(size, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
	painter.drawImage(QPoint((size.width() - scaled.width()) / 2, (size.height() - scaled.height()) / 2), scaled);
	return true;
}

// Splits `target function arg "quoted arg"`.
QStringList splitCall(const QString& call) {
	QStringList out;
	QString cur;
	bool quoted = false;
	bool has = false;
	for (auto ch: call) {
		if (ch == '"') {
			quoted = !quoted;
			has = true;
		} else if (ch.isSpace() && !quoted) {
			if (has) out << cur;
			cur.clear();
			has = false;
		} else {
			cur += ch;
			has = true;
		}
	}
	if (has) out << cur;
	return out;
}

} // namespace

namespace {

bool isTextField(QQuickItem* item) {
	return item && (item->inherits("QQuickTextInput") || item->inherits("QQuickTextEdit"));
}

bool windowWantsVisible(QQuickWindow* w) {
	auto v = w->property("_dsWantVisible");
	return v.isValid() ? v.toBool() : w->isVisible();
}

void collectTextFields(QQuickItem* item, QList<QQuickItem*>& out) {
	if (!item || !item->isVisible()) return;
	if (isTextField(item)) out << item;
	for (auto* child: item->childItems()) collectTextFields(child, out);
}

// The focused text field: a window's activeFocusItem, else a visible field with focus, else the
// first visible field (render windows are never shown, so none is the active window).
QQuickItem* typeTarget() {
	QList<QQuickItem*> fields;
	for (auto* w: QGuiApplication::allWindows()) {
		auto* qw = qobject_cast<QQuickWindow*>(w);
		if (!qw || !windowWantsVisible(qw)) continue;
		if (isTextField(qw->activeFocusItem()) && qw->activeFocusItem()->isVisible()) return qw->activeFocusItem();
		collectTextFields(qw->contentItem(), fields);
	}
	for (auto* f: fields)
		if (f->hasFocus() && f->isEnabled()) return f;
	for (auto* f: fields)
		if (f->isEnabled()) return f;
	return nullptr;
}

void sendKey(QQuickItem* item, int key, const QString& text) {
	QKeyEvent press(QEvent::KeyPress, key, Qt::NoModifier, text);
	QCoreApplication::sendEvent(item, &press);
	QKeyEvent release(QEvent::KeyRelease, key, Qt::NoModifier, text);
	QCoreApplication::sendEvent(item, &release);
}

} // namespace

bool renderTypeText(const QString& text) {
	auto* item = typeTarget();
	if (!item) {
		printErr("QmlHost --type: no visible text field");
		return false;
	}
	item->forceActiveFocus(Qt::OtherFocusReason);
	static const QHash<QString, int> named {{"Enter", Qt::Key_Return}, {"Return", Qt::Key_Return}, {"Escape", Qt::Key_Escape},
	                                         {"Tab", Qt::Key_Tab}, {"Backspace", Qt::Key_Backspace}, {"Down", Qt::Key_Down},
	                                         {"Up", Qt::Key_Up}, {"Left", Qt::Key_Left}, {"Right", Qt::Key_Right}};
	for (qsizetype i = 0; i < text.size(); i++) {
		if (text[i] == '{') {
			auto end = text.indexOf('}', i);
			if (end > i && named.contains(text.mid(i + 1, end - i - 1))) {
				auto key = named.value(text.mid(i + 1, end - i - 1));
				sendKey(item, key, key == Qt::Key_Return ? QStringLiteral("\r") : QString());
				i = end;
				continue;
			}
		}
		auto ch = text[i];
		int key = ch.isLetterOrNumber() || ch.isPunct() || ch.isSymbol() || ch == ' ' ? ch.toUpper().unicode() : 0;
		sendKey(item, key, QString(ch));
	}
	printOut("type " + text + " -> " + QString::fromUtf8(item->metaObject()->className()) + " \"" + item->property("text").toString() + "\"");
	return true;
}

bool renderIpcCall(const QString& call) {
	auto parts = splitCall(call);
	if (parts.size() < 2) {
		printErr("QmlHost --ipc: expected \"target function [args...]\": " + call);
		return false;
	}
	auto* generation = EngineGeneration::currentGeneration();
	if (!generation) {
		printErr("QmlHost --ipc: no running generation");
		return false;
	}
	auto* registry = qs::io::ipc::IpcHandlerRegistry::forGeneration(generation);
	auto* handler = registry->findHandler(parts[0]);
	if (!handler) {
		printErr("QmlHost --ipc: no IpcHandler with target " + parts[0]);
		return false;
	}
	auto* func = handler->findFunction(parts[1]);
	if (!func) {
		printErr("QmlHost --ipc: target " + parts[0] + " has no function " + parts[1]);
		return false;
	}
	auto args = parts.mid(2);
	if (func->argumentTypes.length() != args.length()) {
		printErr(QString("QmlHost --ipc: %1.%2 takes %3 argument(s), got %4")
		             .arg(parts[0], parts[1]).arg(func->argumentTypes.length()).arg(args.length()));
		return false;
	}
	auto storage = qs::io::ipc::IpcCallStorage(*func);
	for (int i = 0; i < args.length(); i++) {
		if (!storage.setArgumentStr(static_cast<size_t>(i), args[i])) {
			printErr(QString("QmlHost --ipc: could not parse argument %1 of %2.%3").arg(i + 1).arg(parts[0], parts[1]));
			return false;
		}
	}
	func->invoke(handler, storage);
	auto ret = storage.getReturnStr();
	printOut("ipc " + parts[0] + " " + parts[1] + (func->returnType.isVoid() ? QString() : " -> " + ret));
	return true;
}

int renderCapture(const HostOptions& o) {
	struct Entry {
		QQuickWindow* window;
		int layer;
		int order;
	};
	QList<Entry> entries;
	int order = 0;
	for (auto* w: QGuiApplication::allWindows()) {
		auto* qw = qobject_cast<QQuickWindow*>(w);
		if (qw == nullptr || !windowWantsVisible(qw)) continue;
		entries.append({qw, win::renderLayerOf(qw), order++});
	}
	std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
		return a.layer < b.layer;
	});

	QImage canvas(o.size, QImage::Format_ARGB32_Premultiplied);
	canvas.fill(Qt::transparent);
	QPainter painter(&canvas);
	if (!paintBackground(painter, o.size, o.background)) {
		printErr("QmlHost --render: bad --background " + o.background);
		return ExitBadArgs;
	}

	int drawn = 0;
	for (const auto& e: entries) {
		auto geometry = e.window->geometry();
		if (geometry.width() <= 0 || geometry.height() <= 0) continue;
		auto image = e.window->grabWindow();
		if (image.isNull()) {
			printErr(QString("QmlHost: could not grab window %1 (%2x%3)")
			             .arg(e.window->objectName())
			             .arg(geometry.width())
			             .arg(geometry.height()));
			continue;
		}
		image.setDevicePixelRatio(1.0);
		QPoint pos = geometry.topLeft();
		const QRect bounds(QPoint(0, 0), o.size);
		if (!bounds.contains(geometry) && geometry.width() <= o.size.width() && geometry.height() <= o.size.height()) {
			pos = QPoint((o.size.width() - geometry.width()) / 2, (o.size.height() - geometry.height()) / 2);
		}
		painter.drawImage(QRect(pos, geometry.size()), image);
		drawn++;
	}
	painter.end();

	QDir().mkpath(QFileInfo(o.outPng).absolutePath());
	if (!canvas.save(o.outPng, "PNG")) {
		printErr("QmlHost: could not write " + QDir::toNativeSeparators(o.outPng));
		return ExitLoadError;
	}
	printOut(QString("rendered %1 window(s) -> %2").arg(drawn).arg(QDir::toNativeSeparators(o.outPng)));
	return ExitOk;
}

} // namespace qmlhost
