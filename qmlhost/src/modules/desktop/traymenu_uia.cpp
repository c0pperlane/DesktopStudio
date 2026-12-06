#include "traymenu_uia.hpp"

#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <vector>

#include <windows.h>
// windows.h first
#include <oleacc.h>
#include <uiautomation.h>
#include <wrl/client.h>

namespace qmlhost::desktop::uia {

using Microsoft::WRL::ComPtr;

qint64 nowMs() {
	return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

namespace {

std::mutex gPopupLock;      // NOLINT
std::vector<HWND> gPopups;  // NOLINT
std::mutex gQueueLock;      // NOLINT
std::condition_variable gQueueCv;                // NOLINT
std::deque<std::shared_ptr<Op>> gQueue;          // NOLINT
std::once_flag gStarted;    // NOLINT

std::vector<HWND> popups() {
	std::lock_guard lock(gPopupLock);
	return gPopups;
}

QString uiaText(BSTR b) {
	auto t = b ? QString::fromWCharArray(b, static_cast<qsizetype>(SysStringLen(b))) : QString();
	auto tab = t.indexOf('\t');
	if (tab >= 0) t.truncate(tab);
	return t.trimmed();
}

struct Item {
	ComPtr<IUIAutomationElement> el;
	TrayMenuNode node;
};

struct Ctx {
	IUIAutomation* a = nullptr;
	IUIAutomationTreeWalker* walker = nullptr;
	Op* op = nullptr;
	int visited = 0;
	[[nodiscard]] bool expired() const { return this->op->cancel || nowMs() >= this->op->deadline; }
};

bool hasText(const std::vector<Item>& items) {
	for (const auto& i: items)
		if (!i.node.separator && !i.node.text.isEmpty()) return true;
	return false;
}

template <typename P>
ComPtr<P> pattern(IUIAutomationElement* el, PATTERNID id) {
	ComPtr<P> p;
	if (FAILED(el->GetCurrentPatternAs(id, IID_PPV_ARGS(&p)))) p.Reset();
	return p;
}

void describe(IUIAutomationElement* el, TrayMenuNode& n) {
	BSTR name = nullptr;
	if (SUCCEEDED(el->get_CurrentName(&name))) {
		n.text = uiaText(name);
		SysFreeString(name);
	}
	BOOL enabled = TRUE;
	if (SUCCEEDED(el->get_CurrentIsEnabled(&enabled))) n.enabled = enabled != FALSE;
	if (auto legacy = pattern<IUIAutomationLegacyIAccessiblePattern>(el, UIA_LegacyIAccessiblePatternId)) {
		DWORD state = 0;
		if (SUCCEEDED(legacy->get_CurrentState(&state))) {
			if (state & STATE_SYSTEM_CHECKED) n.checked = true;
			if (state & STATE_SYSTEM_UNAVAILABLE) n.enabled = false;
			if (state & STATE_SYSTEM_HASPOPUP) n.submenu = true;
		}
	}
	if (auto toggle = pattern<IUIAutomationTogglePattern>(el, UIA_TogglePatternId)) {
		ToggleState ts = ToggleState_Off;
		if (SUCCEEDED(toggle->get_CurrentToggleState(&ts))) n.checked = ts == ToggleState_On;
	}
	if (auto sel = pattern<IUIAutomationSelectionItemPattern>(el, UIA_SelectionItemPatternId)) {
		BOOL selected = FALSE;
		if (SUCCEEDED(sel->get_CurrentIsSelected(&selected))) {
			n.radio = true;
			n.checked = selected != FALSE;
		}
	}
	if (auto ec = pattern<IUIAutomationExpandCollapsePattern>(el, UIA_ExpandCollapsePatternId)) {
		ExpandCollapseState st = ExpandCollapseState_LeafNode;
		if (SUCCEEDED(ec->get_CurrentExpandCollapseState(&st)) && st != ExpandCollapseState_LeafNode) n.submenu = true;
	}
}

// The menu items under `parent`: MenuItem and Separator elements, looking through containers
// (Menu, Pane, Group, ...) but never into a MenuItem (its submenu is the next level).
void collect(Ctx& c, IUIAutomationElement* parent, std::vector<Item>& out, int depth) {
	ComPtr<IUIAutomationElement> child;
	if (FAILED(c.walker->GetFirstChildElement(parent, &child))) return;
	while (child && !c.expired() && c.visited++ < 400 && out.size() < 128) {
		CONTROLTYPEID type = 0;
		child->get_CurrentControlType(&type);
		if (type == UIA_MenuItemControlTypeId) {
			Item it;
			it.el = child;
			describe(child.Get(), it.node);
			out.push_back(std::move(it));
		} else if (type == UIA_SeparatorControlTypeId) {
			Item it;
			it.el = child;
			it.node.separator = true;
			out.push_back(std::move(it));
		} else if (depth < 8) {
			collect(c, child.Get(), out, depth + 1);
		}
		ComPtr<IUIAutomationElement> next;
		if (FAILED(c.walker->GetNextSiblingElement(child.Get(), &next))) break;
		child = next;
	}
}

std::vector<Item> readWindow(Ctx& c, HWND h) {
	std::vector<Item> items;
	if (!IsWindow(h)) return items;
	ComPtr<IUIAutomationElement> el;
	if (FAILED(c.a->ElementFromHandle(h, &el)) || !el) return items;
	c.visited = 0;
	collect(c, el.Get(), items, 0);
	return items;
}

// The first popup of the session that has menu items. Chromium builds its accessibility tree on
// the first UIA query, so an empty answer is retried until the deadline.
std::vector<Item> readRoot(Ctx& c) {
	while (!c.expired()) {
		for (HWND h: popups()) {
			auto items = readWindow(c, h);
			if (hasText(items)) return items;
		}
		Sleep(40);
	}
	return {};
}

// A submenu's items: already in the tree under the item (WPF, MSAA objects), or after
// ExpandCollapse.Expand under the item or in a new popup (WinForms, Chromium, Qt). Only Expand is
// used: a default action could run an item that merely looks like a submenu.
std::vector<Item> openSub(Ctx& c, Item& it, int budgetMs, bool* expanded) {
	*expanded = false;
	std::vector<Item> kids;
	c.visited = 0;
	collect(c, it.el.Get(), kids, 0);
	if (hasText(kids)) return kids;
	size_t known = popups().size();
	auto ec = pattern<IUIAutomationExpandCollapsePattern>(it.el.Get(), UIA_ExpandCollapsePatternId);
	if (!ec || FAILED(ec->Expand())) return {};
	*expanded = true;
	auto until = std::min(c.op->deadline, nowMs() + budgetMs);
	while (nowMs() < until && !c.op->cancel) {
		Sleep(30);
		kids.clear();
		c.visited = 0;
		collect(c, it.el.Get(), kids, 0);
		if (hasText(kids)) return kids;
		auto ps = popups();
		for (size_t i = known; i < ps.size(); i++) {
			kids = readWindow(c, ps[i]);
			if (hasText(kids)) return kids;
		}
	}
	return {};
}

void closeSub(Item& it) {
	if (auto ec = pattern<IUIAutomationExpandCollapsePattern>(it.el.Get(), UIA_ExpandCollapsePatternId)) ec->Collapse();
}

void fillSubs(Ctx& c, std::vector<Item>& level, int depth) {
	for (auto& it: level) {
		if (!it.node.submenu || !it.node.enabled || depth >= 3 || c.expired()) continue;
		bool expanded = false;
		auto kids = openSub(c, it, 600, &expanded);
		if (!kids.empty()) fillSubs(c, kids, depth + 1);
		for (const auto& k: kids) it.node.children << k.node;
		if (expanded) {
			closeSub(it);
			Sleep(30);
		}
	}
}

QList<TrayMenuNode> nodes(const std::vector<Item>& level) {
	QList<TrayMenuNode> out;
	for (const auto& i: level) out << i.node;
	return out;
}

HRESULT invoke(Item& it, QString* how) {
	HRESULT hr = E_FAIL;
	if (auto p = pattern<IUIAutomationInvokePattern>(it.el.Get(), UIA_InvokePatternId)) {
		*how = "Invoke";
		hr = p->Invoke();
		if (SUCCEEDED(hr)) return hr;
	}
	if (auto p = pattern<IUIAutomationTogglePattern>(it.el.Get(), UIA_TogglePatternId)) {
		*how = "Toggle";
		hr = p->Toggle();
		if (SUCCEEDED(hr)) return hr;
	}
	if (auto p = pattern<IUIAutomationSelectionItemPattern>(it.el.Get(), UIA_SelectionItemPatternId)) {
		*how = "Select";
		hr = p->Select();
		if (SUCCEEDED(hr)) return hr;
	}
	if (auto p = pattern<IUIAutomationLegacyIAccessiblePattern>(it.el.Get(), UIA_LegacyIAccessiblePatternId)) {
		*how = "DoDefaultAction";
		hr = p->DoDefaultAction();
	}
	return hr;
}

void runParse(Ctx& c) {
	auto level = readRoot(c);
	if (!hasText(level)) {
		c.op->detail = c.op->cancel ? "cancelled" : "no menu items through UI Automation";
		return;
	}
	fillSubs(c, level, 0);
	c.op->items = nodes(level);
	c.op->ok = true;
	c.op->detail = QString("%1 item(s) via UI Automation").arg(level.size());
}

void runActivate(Ctx& c) {
	auto level = readRoot(c);
	if (!hasText(level)) {
		c.op->detail = "no menu items through UI Automation";
		return;
	}
	const auto& path = c.op->path;
	const auto& texts = c.op->texts;
	for (qsizetype depth = 0; depth < path.size(); depth++) {
		auto here = nodes(level);
		int index = trayMenuLocate(here, path[depth], texts.value(depth));
		if (index < 0) {
			c.op->detail = QString("\"%1\" not found at level %2").arg(texts.value(depth)).arg(depth);
			return;
		}
		auto& it = level[static_cast<size_t>(index)];
		if (!it.node.enabled) {
			c.op->refused = true;
			c.op->detail = QString("\"%1\" is disabled").arg(it.node.text);
			return;
		}
		if (depth == path.size() - 1) {
			if (it.node.submenu && !it.node.radio) {
				// A submenu item with nothing to run (Invoke would only open it).
				std::vector<Item> kids;
				c.visited = 0;
				collect(c, it.el.Get(), kids, 0);
				if (hasText(kids)) {
					c.op->detail = "target is a submenu";
					return;
				}
			}
			QString how;
			c.op->invoking = true;
			HRESULT hr = invoke(it, &how);
			// A handler that opens a modal dialog keeps the provider busy: UIA times out after
			// the item already ran.
			c.op->ok = SUCCEEDED(hr) || hr == UIA_E_TIMEOUT;
			c.op->detail = c.op->ok ? QString("ran via UI Automation %1").arg(how)
			                        : QString("UI Automation %1 failed (0x%2)").arg(how).arg(static_cast<quint32>(hr), 8, 16, QChar('0'));
			return;
		}
		bool expanded = false;
		auto kids = openSub(c, it, 700, &expanded);
		if (!hasText(kids)) {
			c.op->detail = QString("submenu \"%1\" did not open").arg(it.node.text);
			return;
		}
		level = std::move(kids);
	}
	c.op->detail = "empty path";
}

DWORD WINAPI workerThread(void*) {
	CoInitializeEx(nullptr, COINIT_MULTITHREADED);
	ComPtr<IUIAutomation> a;
	if (FAILED(CoCreateInstance(__uuidof(CUIAutomation8), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&a))))
		CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&a));
	ComPtr<IUIAutomationTreeWalker> walker;
	if (a) {
		ComPtr<IUIAutomation2> a2;
		if (SUCCEEDED(a.As(&a2))) {
			// A hung app must not hold the worker: every cross-process call is bounded.
			a2->put_ConnectionTimeout(800);
			a2->put_TransactionTimeout(1200);
		}
		a->get_ControlViewWalker(&walker);
	}
	while (true) {
		std::shared_ptr<Op> op;
		{
			std::unique_lock lock(gQueueLock);
			gQueueCv.wait(lock, [] { return !gQueue.empty(); });
			op = std::move(gQueue.front());
			gQueue.pop_front();
		}
		if (!op) break;
		if (!a || !walker) {
			op->detail = "UI Automation unavailable";
		} else if (!op->cancel) {
			Ctx c;
			c.a = a.Get();
			c.walker = walker.Get();
			c.op = op.get();
			if (op->kind == Op::Parse) runParse(c);
			else runActivate(c);
		}
		op->done = true;
	}
	walker.Reset();
	a.Reset();
	CoUninitialize();
	return 0;
}

} // namespace

void clearPopups() {
	std::lock_guard lock(gPopupLock);
	gPopups.clear();
}

void addPopup(HWND popup) {
	std::lock_guard lock(gPopupLock);
	for (HWND h: gPopups)
		if (h == popup) return;
	gPopups.push_back(popup);
}

void start(std::shared_ptr<Op> op) {
	std::call_once(gStarted, [] {
		if (HANDLE t = CreateThread(nullptr, 0, workerThread, nullptr, 0, nullptr)) CloseHandle(t);
	});
	{
		std::lock_guard lock(gQueueLock);
		gQueue.push_back(std::move(op));
	}
	gQueueCv.notify_one();
}

} // namespace qmlhost::desktop::uia
