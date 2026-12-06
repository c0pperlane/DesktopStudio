#include "config.hpp"

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>

#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qjsonarray.h>
#include <qjsondocument.h>
#include <qset.h>

#include "modules/desktop/common.hpp"
#include "modules/desktop/shortcutdefaults.hpp"

namespace qmlhost::wm {

// ---- colours ------------------------------------------------------------------------------
QString ColourSpec::text() const {
	if (!this->schemeKey.isEmpty()) return QString("scheme:%1/%2").arg(this->schemeKey).arg(this->alpha, 2, 16, QChar('0'));
	if (this->literal.isValid()) return this->literal.name(QColor::HexArgb);
	return "none";
}

namespace {

bool hexColour(const QString& h, bool alphaLast, QColor* out) {
	bool ok = false;
	auto v = h.toUInt(&ok, 16);
	if (!ok) return false;
	if (h.size() == 6) {
		*out = QColor::fromRgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
		return true;
	}
	if (h.size() == 8) {
		if (alphaLast) *out = QColor::fromRgb((v >> 24) & 0xff, (v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff);
		else *out = QColor::fromRgb((v >> 16) & 0xff, (v >> 8) & 0xff, v & 0xff, (v >> 24) & 0xff);
		return true;
	}
	return false;
}

QString lastSegment(const QString& path) {
	auto i = path.lastIndexOf('.');
	return i < 0 ? path : path.mid(i + 1);
}

// Comma-safe splitter for hyprland.conf directives: ignores commas inside (...), [...], {...}, "...", '...'.
QStringList splitTopLevelCommas(const QString& line) {
	QStringList parts;
	QString cur;
	int paren = 0, bracket = 0, brace = 0;
	QChar quote;
	for (qsizetype i = 0; i < line.size(); ++i) {
		const QChar c = line[i];
		if (!quote.isNull()) {
			if (c == '\\' && i + 1 < line.size()) {
				cur += c;
				cur += line[++i];
				continue;
			}
			if (c == quote) quote = QChar();
			cur += c;
			continue;
		}
		if (c == '"' || c == '\'') {
			quote = c;
			cur += c;
			continue;
		}
		if (c == '\\' && i + 1 < line.size()) {
			cur += c;
			cur += line[++i];
			continue;
		}
		if (c == '(') paren++;
		else if (c == ')' && paren > 0) paren--;
		else if (c == '[') bracket++;
		else if (c == ']' && bracket > 0) bracket--;
		else if (c == '{') brace++;
		else if (c == '}' && brace > 0) brace--;
		else if (c == ',' && paren == 0 && bracket == 0 && brace == 0) {
			parts.append(cur.trimmed());
			cur.clear();
			continue;
		}
		cur += c;
	}
	parts.append(cur.trimmed());
	return parts;
}

// Single-pass `$var` expander: never re-expands substituted text or corrupts match offsets.
QString expandDollarVars(const QString& input, const QHash<QString, QString>& vars) {
	if (!input.contains('$') || vars.isEmpty()) return input;
	QString out;
	out.reserve(input.size() + 16);
	const qsizetype n = input.size();
	qsizetype i = 0;
	while (i < n) {
		if (input[i] == '$' && i + 1 < n && (input[i + 1].isLetterOrNumber() || input[i + 1] == '_')) {
			qsizetype j = i + 1;
			while (j < n && (input[j].isLetterOrNumber() || input[j] == '_')) ++j;
			// Pick longest defined variable prefix (Hyprland `$mainModSHIFT` -> `$mainMod` + `SHIFT` if `mainMod` exists).
			bool matched = false;
			for (qsizetype end = j; end > i + 1; --end) {
				const auto name = input.mid(i + 1, end - (i + 1));
				if (vars.contains(name)) {
					out += vars.value(name);
					i = end;
					matched = true;
					break;
				}
			}
			if (!matched) {
				out += input.mid(i, j - i);
				i = j;
			}
		} else {
			out += input[i++];
		}
	}
	return out;
}

} // namespace

ColourSpec parseColour(const QString& textIn) {
	ColourSpec spec;
	auto text = textIn.trimmed();
	if (text.isEmpty()) return spec;
	if (text.startsWith("scheme:", Qt::CaseInsensitive)) {
		auto rest = text.mid(7);
		auto slash = rest.indexOf('/');
		spec.schemeKey = slash < 0 ? rest : rest.left(slash);
		if (slash >= 0) spec.alpha = static_cast<int>(rest.mid(slash + 1).toUInt(nullptr, 16) & 0xff);
		return spec;
	}
	static const QRegularExpression first(R"((rgba?\([^)]*\)|0x[0-9a-fA-F]{8}|#[0-9a-fA-F]{6,8}))");
	auto m = first.match(text);
	if (!m.hasMatch()) return spec;
	auto c = m.captured(1);
	if (c.startsWith("0x", Qt::CaseInsensitive)) {
		hexColour(c.mid(2), false, &spec.literal);
		return spec;
	}
	if (c.startsWith('#')) {
		hexColour(c.mid(1), false, &spec.literal);
		return spec;
	}
	bool rgba = c.startsWith("rgba", Qt::CaseInsensitive);
	auto inner = c.mid(c.indexOf('(') + 1);
	inner.chop(1);
	inner = inner.trimmed();
	static const QRegularExpression sym(R"(^\$\{([\w.]+)\}([0-9a-fA-F]{0,2})$)");
	if (auto s = sym.match(inner); s.hasMatch()) {
		spec.schemeKey = lastSegment(s.captured(1));
		spec.alpha = s.captured(2).isEmpty() ? 255 : static_cast<int>(s.captured(2).toUInt(nullptr, 16));
		return spec;
	}
	if (inner.contains(',')) {
		auto parts = inner.split(',');
		if (parts.size() < 3) return spec;
		int a = 255;
		if (rgba && parts.size() >= 4) {
			auto av = parts[3].trimmed().toDouble();
			a = av <= 1.0 ? static_cast<int>(std::lround(av * 255)) : static_cast<int>(av);
		}
		spec.literal = QColor::fromRgb(parts[0].trimmed().toInt(), parts[1].trimmed().toInt(), parts[2].trimmed().toInt(), std::clamp(a, 0, 255));
		return spec;
	}
	hexColour(inner, true, &spec.literal);
	return spec;
}

bool WindowRule::matches(const QString& appClass, const QString& winClass, const QString& title) const {
	auto test = [](const QString& re, const QString& value) {
		QRegularExpression rx(re, QRegularExpression::CaseInsensitiveOption);
		return rx.isValid() && rx.match(value).hasMatch();
	};
	if (this->classRe.isEmpty() && this->titleRe.isEmpty()) return false;
	if (!this->classRe.isEmpty() && !test(this->classRe, appClass) && !test(this->classRe, winClass)) return false;
	if (!this->titleRe.isEmpty() && !test(this->titleRe, title)) return false;
	return true;
}

TilingConfig defaultTilingConfig() {
	TilingConfig c;
	c.layout.gapsIn = Insets::all(5);
	c.layout.gapsOut = Insets::all(20);
	c.borderSize = 2;
	c.rounding = 10;
	c.activeBorder = parseColour("scheme:primary/ff");
	c.inactiveBorder = parseColour("scheme:outline_variant/ff");
	return c;
}

// ---- Lua subset ---------------------------------------------------------------------------
namespace {

struct Tok {
	enum Kind { Name, Num, Str, Op, End } kind = End;
	QString text;
	double num = 0;
	int line = 0;
};

QList<Tok> tokenize(const QString& s) {
	QList<Tok> out;
	int line = 1;
	qsizetype i = 0;
	auto n = s.size();
	auto longBracket = [&](qsizetype at, qsizetype* contentStart) -> int {
		if (at >= n || s[at] != '[') return -1;
		qsizetype j = at + 1;
		int level = 0;
		while (j < n && s[j] == '=') level++, j++;
		if (j < n && s[j] == '[') {
			*contentStart = j + 1;
			return level;
		}
		return -1;
	};
	auto closeLong = [&](qsizetype from, int level) -> qsizetype {
		QString close = "]" + QString(level, '=') + "]";
		auto e = s.indexOf(close, from);
		return e < 0 ? n : e;
	};
	while (i < n) {
		QChar c = s[i];
		if (c == '\n') {
			line++;
			i++;
			continue;
		}
		if (c.isSpace()) {
			i++;
			continue;
		}
		if (c == '-' && i + 1 < n && s[i + 1] == '-') {
			qsizetype cs = 0;
			int level = longBracket(i + 2, &cs);
			if (level >= 0) {
				auto e = closeLong(cs, level);
				line += static_cast<int>(s.mid(i, e - i).count('\n'));
				i = e + level + 2;
			} else {
				while (i < n && s[i] != '\n') i++;
			}
			continue;
		}
		Tok t;
		t.line = line;
		if (c.isLetter() || c == '_') {
			auto st = i;
			while (i < n && (s[i].isLetterOrNumber() || s[i] == '_')) i++;
			t.kind = Tok::Name;
			t.text = s.mid(st, i - st);
			out.append(t);
			continue;
		}
		if (c.isDigit() || (c == '.' && i + 1 < n && s[i + 1].isDigit())) {
			auto st = i;
			if (c == '0' && i + 1 < n && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
				i += 2;
				while (i < n && (s[i].isLetterOrNumber())) i++;
				t.num = static_cast<double>(s.mid(st + 2, i - st - 2).toULongLong(nullptr, 16));
			} else {
				while (i < n && (s[i].isDigit() || s[i] == '.' || s[i] == 'e' || s[i] == 'E' ||
				                 ((s[i] == '-' || s[i] == '+') && (s[i - 1] == 'e' || s[i - 1] == 'E'))))
					i++;
				t.num = s.mid(st, i - st).toDouble();
			}
			t.kind = Tok::Num;
			t.text = s.mid(st, i - st);
			out.append(t);
			continue;
		}
		if (c == '"' || c == '\'') {
			QString v;
			i++;
			while (i < n && s[i] != c) {
				if (s[i] == '\\' && i + 1 < n) {
					QChar e = s[i + 1];
					if (e == 'n') v += '\n';
					else if (e == 't') v += '\t';
					else v += e;
					i += 2;
					continue;
				}
				if (s[i] == '\n') line++;
				v += s[i++];
			}
			i++;
			t.kind = Tok::Str;
			t.text = v;
			out.append(t);
			continue;
		}
		if (c == '[') {
			qsizetype cs = 0;
			int level = longBracket(i, &cs);
			if (level >= 0) {
				auto e = closeLong(cs, level);
				t.kind = Tok::Str;
				t.text = s.mid(cs, e - cs);
				line += static_cast<int>(t.text.count('\n'));
				i = e + level + 2;
				out.append(t);
				continue;
			}
		}
		static const QStringList ops2 {"..", "==", "~=", "<=", ">=", "::", "//"};
		t.kind = Tok::Op;
		if (s.mid(i, 3) == "...") {
			t.text = "...";
			i += 3;
		} else if (ops2.contains(s.mid(i, 2))) {
			t.text = s.mid(i, 2);
			i += 2;
		} else {
			t.text = QString(c);
			i++;
		}
		out.append(t);
	}
	Tok end;
	end.line = line;
	out.append(end);
	return out;
}

struct Table;
struct LuaFunc;
struct Value {
	enum Kind { Nil, Bool, Num, Str, Tab, Func, Sym, Unknown } kind = Nil;
	bool b = false;
	double n = 0;
	QString s;
	std::shared_ptr<Table> t;
	std::shared_ptr<LuaFunc> fn;
	static Value str(const QString& v) {
		Value x;
		x.kind = Str;
		x.s = v;
		return x;
	}
	static Value num(double v) {
		Value x;
		x.kind = Num;
		x.n = v;
		return x;
	}
	static Value boolean(bool v) {
		Value x;
		x.kind = Bool;
		x.b = v;
		return x;
	}
	static Value sym(const QString& p) {
		Value x;
		x.kind = Sym;
		x.s = p;
		return x;
	}
	static Value unknown(const QString& p = {}) {
		Value x;
		x.kind = Unknown;
		x.s = p;
		return x;
	}
	[[nodiscard]] bool truthy() const { return !(this->kind == Nil || (this->kind == Bool && !this->b)); }
	[[nodiscard]] QString asText() const {
		switch (this->kind) {
		case Str: return this->s;
		case Num: {
			if (std::floor(this->n) == this->n && std::abs(this->n) < 1e15) return QString::number(static_cast<qlonglong>(this->n));
			return QString::number(this->n);
		}
		case Bool: return this->b ? "true" : "false";
		case Sym: return "${" + this->s + "}";
		default: return {};
		}
	}
};

struct Table {
	QMap<QString, Value> map;
	QList<Value> list;
};

struct LuaFunc {
	QList<Tok> toks;
	qsizetype bodyStart = 0;
	qsizetype bodyEnd = 0;
	QString file;
	QStringList params;
	QHash<QString, Value> capturedLocals;
};

Value makeDspValue(const QString& dsp, const QString& arg) {
	Value v;
	v.kind = Value::Tab;
	v.t = std::make_shared<Table>();
	v.t->map.insert("_dsp", Value::str(dsp));
	v.t->map.insert("_arg", Value::str(arg));
	return v;
}

QVariant toVariant(const Value& v) {
	switch (v.kind) {
	case Value::Bool: return v.b;
	case Value::Num: return v.n;
	case Value::Str: return v.s;
	case Value::Sym: return v.asText();
	case Value::Tab: {
		if (v.t->map.isEmpty()) {
			QVariantList l;
			for (const auto& x: v.t->list) l.append(toVariant(x));
			return l;
		}
		QVariantMap m;
		for (auto it = v.t->map.begin(); it != v.t->map.end(); ++it) m.insert(it.key(), toVariant(it.value()));
		for (qsizetype i = 0; i < v.t->list.size(); i++) m.insert(QString::number(i + 1), toVariant(v.t->list[i]));
		return m;
	}
	default: return {};
	}
}

void mergeInto(QVariantMap& dst, const QVariantMap& src) {
	for (auto it = src.begin(); it != src.end(); ++it) {
		if (it.value().typeId() == QMetaType::QVariantMap && dst.value(it.key()).typeId() == QMetaType::QVariantMap) {
			auto sub = dst.value(it.key()).toMap();
			mergeInto(sub, it.value().toMap());
			dst.insert(it.key(), sub);
		} else {
			dst.insert(it.key(), it.value());
		}
	}
}

class LuaEval {
public:
	explicit LuaEval(const FileSet& files): files(files) {
		this->globals.insert("HOME", Value::str(desktop::homeDir()));
	}

	LuaResult result;
	QMap<QString, QList<QVariantMap>> tagMatches;
	QMap<QString, QVariantMap> tagRules;

	Value runModule(const QString& mod) {
		if (this->modules.contains(mod)) return this->modules.value(mod);
		auto path = this->resolve(mod);
		if (path.isEmpty()) {
			auto v = Value::sym(mod);
			this->modules.insert(mod, v);
			return v;
		}
		if (this->depth > 24) return Value::unknown();
		this->modules.insert(mod, Value::unknown());
		this->depth++;
		auto v = this->runFile(path);
		this->depth--;
		this->modules.insert(mod, v);
		return v;
	}

	Value runFile(const QString& path) {
		Frame f;
		f.toks = tokenize(this->files.value(path));
		f.file = path;
		this->frames.append(&f);
		Value ret;
		while (f.peek().kind != Tok::End) {
			if (this->statement(f, &ret)) break;
		}
		this->frames.removeLast();
		return ret;
	}

	[[nodiscard]] QString resolve(const QString& mod) const {
		auto base = QString(mod).replace('.', '/');
		for (const auto& c: {base + ".lua", base + "/init.lua", "custom/" + base + ".lua"})
			if (this->files.contains(c)) return c;
		return {};
	}

private:
	struct Frame {
		QList<Tok> toks;
		qsizetype pos = 0;
		qsizetype limit = -1;
		QString file;
		QHash<QString, Value> locals;
		bool atEnd() const {
			if (this->limit >= 0 && this->pos >= this->limit) return true;
			return this->peek().kind == Tok::End;
		}
		const Tok& peek(qsizetype k = 0) const {
			auto i = std::min(this->pos + k, this->toks.size() - 1);
			return this->toks[i];
		}
		Tok next() {
			auto t = this->peek();
			if (this->pos < this->toks.size() - 1) this->pos++;
			return t;
		}
		bool isOp(const char* op, qsizetype k = 0) const { return this->peek(k).kind == Tok::Op && this->peek(k).text == QLatin1String(op); }
		bool isName(const char* name, qsizetype k = 0) const { return this->peek(k).kind == Tok::Name && this->peek(k).text == QLatin1String(name); }
		bool accept(const char* op) {
			if (!this->isOp(op)) return false;
			this->next();
			return true;
		}
	};

	static void skipBlock(Frame& f) {
		int depth = 1;
		while (f.peek().kind != Tok::End && depth > 0) {
			auto t = f.next();
			if (t.kind != Tok::Name) continue;
			if (t.text == "function" || t.text == "if" || t.text == "do" || t.text == "repeat") depth++;
			else if (t.text == "end" || t.text == "until") depth--;
		}
	}

	// Skips up to matching `elseif`, `else`, or `end` at depth 0 of the current `if` statement.
	static void skipIfBranch(Frame& f) {
		int depth = 0;
		while (!f.atEnd()) {
			const auto& p = f.peek();
			if (p.kind == Tok::Name) {
				if (depth == 0 && (p.text == "elseif" || p.text == "else" || p.text == "end")) return;
				if (p.text == "function" || p.text == "if" || p.text == "do" || p.text == "repeat") depth++;
				else if (p.text == "end" || p.text == "until") depth--;
			}
			f.next();
		}
	}

	Value parseFunctionValue(Frame& f) {
		auto fn = std::make_shared<LuaFunc>();
		fn->toks = f.toks;
		fn->file = f.file;
		fn->capturedLocals = f.locals;
		if (f.accept("(")) {
			while (f.peek().kind != Tok::End && !f.isOp(")")) {
				if (f.peek().kind == Tok::Name) fn->params.append(f.next().text);
				else f.next();
				f.accept(",");
			}
			f.accept(")");
		}
		fn->bodyStart = f.pos;
		skipBlock(f);
		fn->bodyEnd = std::max<qsizetype>(fn->bodyStart, f.pos - 1); // before `end`
		Value v;
		v.kind = Value::Func;
		v.fn = fn;
		return v;
	}

	Value invokeLuaFunc(const std::shared_ptr<LuaFunc>& fn, const QList<Value>& args, QList<QPair<QString, QString>>* capturedDispatches = nullptr) {
		if (!fn || this->depth > 24) return Value::unknown();
		Frame sub;
		sub.toks = fn->toks;
		sub.pos = fn->bodyStart;
		sub.limit = fn->bodyEnd;
		sub.file = fn->file;
		sub.locals = fn->capturedLocals;
		for (qsizetype i = 0; i < fn->params.size(); ++i) {
			sub.locals.insert(fn->params[i], args.value(i));
		}
		auto* prevCapture = this->dispatchSink;
		if (capturedDispatches) this->dispatchSink = capturedDispatches;
		this->depth++;
		this->frames.append(&sub);
		Value ret;
		while (!sub.atEnd()) {
			if (this->statement(sub, &ret)) break;
		}
		this->frames.removeLast();
		this->depth--;
		this->dispatchSink = prevCapture;
		return ret;
	}

	bool runIfStatement(Frame& f, Value* ret) {
		f.next(); // consume `if`
		bool branchExecuted = false;
		for (;;) {
			auto cond = this->expr(f);
			if (f.isName("then")) f.next();
			bool take = false;
			if (!branchExecuted) {
				if (cond.kind == Value::Unknown || cond.kind == Value::Sym) {
					// Unknown helper guard (e.g. `if is_file_exists(...) then`): take first branch, skip else.
					take = true;
				} else {
					take = cond.truthy();
				}
			}
			if (take) {
				branchExecuted = true;
				while (!f.atEnd() && !f.isName("elseif") && !f.isName("else") && !f.isName("end")) {
					if (this->statement(f, ret)) return true;
				}
			} else {
				skipIfBranch(f);
			}
			if (f.isName("elseif")) {
				f.next();
				continue;
			}
			if (f.isName("else")) {
				f.next();
				if (!branchExecuted) {
					while (!f.atEnd() && !f.isName("end")) {
						if (this->statement(f, ret)) return true;
					}
				} else {
					skipIfBranch(f);
				}
			}
			if (f.isName("end")) f.next();
			break;
		}
		return false;
	}

	bool runForStatement(Frame& f, Value* ret) {
		f.next(); // consume `for`
		// Numeric: `for var = start, stop [, step] do ... end`
		if (f.peek().kind == Tok::Name && f.isOp("=", 1)) {
			auto varName = f.next().text;
			f.next(); // '='
			auto startV = this->expr(f);
			f.accept(",");
			auto stopV = this->expr(f);
			Value stepV = Value::num(1);
			if (f.accept(",")) stepV = this->expr(f);
			if (f.isName("do")) f.next();
			auto bodyStart = f.pos;
			skipBlock(f);
			auto afterEnd = f.pos;
			auto bodyEnd = std::max<qsizetype>(bodyStart, afterEnd - 1);

			if (startV.kind == Value::Num && stopV.kind == Value::Num && stepV.kind == Value::Num && stepV.n != 0) {
				this->loopDepth++;
				int iters = 0;
				for (double cur = startV.n; (stepV.n > 0 ? cur <= stopV.n : cur >= stopV.n) && iters < 128; cur += stepV.n, ++iters) {
					f.locals.insert(varName, Value::num(cur));
					f.pos = bodyStart;
					auto oldLimit = f.limit;
					f.limit = bodyEnd;
					while (!f.atEnd()) {
						if (this->statement(f, ret)) {
							f.limit = oldLimit;
							this->loopDepth--;
							f.pos = afterEnd;
							return true;
						}
					}
					f.limit = oldLimit;
				}
				this->loopDepth--;
			}
			f.pos = afterEnd;
			return false;
		}

		// Generic: `for k [, v] in ipairs(tbl) | pairs(tbl) do ... end`
		QStringList vars;
		while (f.peek().kind == Tok::Name && !f.isName("in")) {
			vars.append(f.next().text);
			if (!f.accept(",")) break;
		}
		Value iterTarget;
		bool isIpairs = false;
		if (f.isName("in")) {
			f.next();
			if ((f.isName("ipairs") || f.isName("pairs")) && f.isOp("(", 1)) {
				isIpairs = f.next().text == "ipairs";
				f.next(); // '('
				iterTarget = this->expr(f);
				f.accept(")");
			} else {
				iterTarget = this->expr(f);
			}
		}
		while (!f.atEnd() && !f.isName("do")) f.next();
		if (f.isName("do")) f.next();
		auto bodyStart = f.pos;
		skipBlock(f);
		auto afterEnd = f.pos;
		auto bodyEnd = std::max<qsizetype>(bodyStart, afterEnd - 1);

		if (iterTarget.kind == Value::Tab && iterTarget.t) {
			QList<QPair<Value, Value>> pairsList;
			for (qsizetype idx = 0; idx < iterTarget.t->list.size(); ++idx) {
				pairsList.append({Value::num(static_cast<double>(idx + 1)), iterTarget.t->list[idx]});
			}
			if (!isIpairs) {
				for (auto it = iterTarget.t->map.begin(); it != iterTarget.t->map.end(); ++it) {
					pairsList.append({Value::str(it.key()), it.value()});
				}
			}
			this->loopDepth++;
			int iters = 0;
			for (const auto& kv: pairsList) {
				if (++iters > 256) break;
				if (!vars.isEmpty()) f.locals.insert(vars[0], kv.first);
				if (vars.size() >= 2) f.locals.insert(vars[1], kv.second);
				f.pos = bodyStart;
				auto oldLimit = f.limit;
				f.limit = bodyEnd;
				while (!f.atEnd()) {
					if (this->statement(f, ret)) {
						f.limit = oldLimit;
						this->loopDepth--;
						f.pos = afterEnd;
						return true;
					}
				}
				f.limit = oldLimit;
			}
			this->loopDepth--;
		}
		f.pos = afterEnd;
		return false;
	}

	bool statement(Frame& f, Value* ret) {
		if (f.atEnd()) return false;
		const auto& t = f.peek();
		if (t.kind == Tok::Op) {
			f.next();
			return false;
		}
		if (t.kind != Tok::Name) {
			f.next();
			return false;
		}
		auto w = t.text;
		if (w == "local") {
			f.next();
			if (f.isName("function")) {
				f.next();
				auto fnName = f.next().text;
				auto fnVal = this->parseFunctionValue(f);
				// Allow recursive local functions (e.g. flatten_keybinds) to see themselves.
				if (fnVal.fn) fnVal.fn->capturedLocals.insert(fnName, fnVal);
				f.locals.insert(fnName, fnVal);
				return false;
			}
			QStringList names;
			while (f.peek().kind == Tok::Name) {
				names << f.next().text;
				if (f.isOp("<")) {
					while (f.peek().kind != Tok::End && !f.isOp(">")) f.next();
					f.accept(">");
				}
				if (!f.accept(",")) break;
			}
			if (f.accept("=")) {
				QList<Value> values;
				do values.append(this->expr(f));
				while (f.accept(","));
				for (qsizetype i = 0; i < names.size(); i++) f.locals.insert(names[i], values.value(i));
			} else {
				for (const auto& n: names) f.locals.insert(n, Value());
			}
			return false;
		}
		if (w == "function") {
			f.next();
			QString fnName;
			while (f.peek().kind == Tok::Name || f.isOp(".") || f.isOp(":")) {
				fnName += f.next().text;
			}
			auto fnVal = this->parseFunctionValue(f);
			if (!fnName.isEmpty() && !fnName.contains('.') && !fnName.contains(':')) {
				this->globals.insert(fnName, fnVal);
			}
			return false;
		}
		if (w == "return") {
			f.next();
			if (f.atEnd() || f.isName("end") || f.isName("else") || f.isName("elseif")) {
				*ret = Value();
			} else {
				*ret = this->expr(f);
			}
			return true;
		}
		if (w == "if") {
			return this->runIfStatement(f, ret);
		}
		if (w == "for") {
			return this->runForStatement(f, ret);
		}
		if (w == "while") {
			f.next();
			while (!f.atEnd() && !f.isName("do")) f.next();
			if (f.isName("do")) {
				f.next();
				skipBlock(f);
			}
			return false;
		}
		if (w == "do" || w == "repeat") {
			f.next();
			skipBlock(f);
			return false;
		}
		if (w == "then" || w == "else" || w == "elseif" || w == "end" || w == "until" || w == "break" || w == "goto") {
			f.next();
			return false;
		}

		// Assignment (variable or table field/index) or call statement.
		auto start = f.pos;
		QString path;
		bool plain = true;
		Value parentTbl;
		Value lastKey;
		auto target = this->suffixed(f, &path, &plain, true, &parentTbl, &lastKey);
		if (f.isOp("=")) {
			f.next();
			auto v = this->expr(f);
			if (parentTbl.kind == Value::Tab && parentTbl.t && (lastKey.kind == Value::Str || lastKey.kind == Value::Num)) {
				if (lastKey.kind == Value::Num && std::floor(lastKey.n) == lastKey.n && lastKey.n >= 1 && lastKey.n <= parentTbl.t->list.size() + 1) {
					const auto idx = static_cast<qsizetype>(lastKey.n) - 1;
					if (idx == parentTbl.t->list.size()) parentTbl.t->list.append(v);
					else parentTbl.t->list[idx] = v;
				} else {
					parentTbl.t->map.insert(lastKey.asText(), v);
				}
			} else if (plain && !path.contains('.')) {
				if (f.locals.contains(path)) f.locals.insert(path, v);
				else this->globals.insert(path, v);
			}
			return false;
		}
		if (f.isOp(",")) {
			while (!f.atEnd() && !f.isOp("=")) f.next();
			f.accept("=");
			this->expr(f);
			return false;
		}
		Q_UNUSED(target);
		if (f.pos == start) f.next();
		return false;
	}

	Value lookup(Frame& f, const QString& name) {
		if (f.locals.contains(name)) return f.locals.value(name);
		if (this->globals.contains(name)) return this->globals.value(name);
		return Value::unknown(name);
	}

	Value expr(Frame& f) {
		auto v = this->andExpr(f);
		while (f.isName("or")) {
			f.next();
			auto r = this->andExpr(f);
			if (v.kind == Value::Unknown) v = r;
			else if (!v.truthy()) v = r;
		}
		return v;
	}

	Value andExpr(Frame& f) {
		auto v = this->cmpExpr(f);
		while (f.isName("and")) {
			f.next();
			auto r = this->cmpExpr(f);
			if (v.kind == Value::Unknown) v = r;
			else if (v.truthy()) v = r;
		}
		return v;
	}

	static Value evalCompare(const QString& op, const Value& a, const Value& b) {
		if (a.kind == Value::Unknown || b.kind == Value::Unknown || a.kind == Value::Sym || b.kind == Value::Sym) {
			return Value::unknown();
		}
		if (op == "==" || op == "~=") {
			bool eq = false;
			if (a.kind == b.kind) {
				switch (a.kind) {
				case Value::Nil: eq = true; break;
				case Value::Bool: eq = (a.b == b.b); break;
				case Value::Num: eq = (a.n == b.n); break;
				case Value::Str: eq = (a.s == b.s); break;
				case Value::Tab: eq = (a.t == b.t); break;
				case Value::Func: eq = (a.fn == b.fn); break;
				default: break;
				}
			}
			return Value::boolean(op == "==" ? eq : !eq);
		}
		if (a.kind == Value::Num && b.kind == Value::Num) {
			if (op == "<") return Value::boolean(a.n < b.n);
			if (op == ">") return Value::boolean(a.n > b.n);
			if (op == "<=") return Value::boolean(a.n <= b.n);
			if (op == ">=") return Value::boolean(a.n >= b.n);
		}
		if (a.kind == Value::Str && b.kind == Value::Str) {
			if (op == "<") return Value::boolean(a.s < b.s);
			if (op == ">") return Value::boolean(a.s > b.s);
			if (op == "<=") return Value::boolean(a.s <= b.s);
			if (op == ">=") return Value::boolean(a.s >= b.s);
		}
		return Value::unknown();
	}

	Value cmpExpr(Frame& f) {
		auto v = this->concatExpr(f);
		while (f.isOp("==") || f.isOp("~=") || f.isOp("<") || f.isOp(">") || f.isOp("<=") || f.isOp(">=")) {
			auto op = f.next().text;
			auto r = this->concatExpr(f);
			v = evalCompare(op, v, r);
		}
		return v;
	}

	Value concatExpr(Frame& f) {
		auto v = this->addExpr(f);
		if (f.isOp("..")) {
			f.next();
			auto r = this->concatExpr(f);
			if (v.kind == Value::Unknown || r.kind == Value::Unknown || v.kind == Value::Nil || r.kind == Value::Nil) return Value::unknown();
			return Value::str(v.asText() + r.asText());
		}
		return v;
	}

	Value addExpr(Frame& f) {
		auto v = this->mulExpr(f);
		while (f.isOp("+") || f.isOp("-")) {
			bool plus = f.next().text == "+";
			auto r = this->mulExpr(f);
			if (v.kind == Value::Num && r.kind == Value::Num) v = Value::num(plus ? v.n + r.n : v.n - r.n);
			else v = Value::unknown();
		}
		return v;
	}

	Value mulExpr(Frame& f) {
		auto v = this->unary(f);
		while (f.isOp("*") || f.isOp("/") || f.isOp("%") || f.isOp("//")) {
			auto op = f.next().text;
			auto r = this->unary(f);
			if (v.kind == Value::Num && r.kind == Value::Num && !(op != "*" && r.n == 0)) {
				if (op == "*") v = Value::num(v.n * r.n);
				else if (op == "/") v = Value::num(v.n / r.n);
				else if (op == "//") v = Value::num(std::floor(v.n / r.n));
				else v = Value::num(std::fmod(v.n, r.n));
			} else {
				v = Value::unknown();
			}
		}
		return v;
	}

	Value unary(Frame& f) {
		if (f.isOp("-")) {
			f.next();
			auto v = this->unary(f);
			return v.kind == Value::Num ? Value::num(-v.n) : Value::unknown();
		}
		if (f.isName("not")) {
			f.next();
			auto v = this->unary(f);
			return v.kind == Value::Unknown ? v : Value::boolean(!v.truthy());
		}
		if (f.isOp("#")) {
			f.next();
			auto v = this->unary(f);
			if (v.kind == Value::Tab && v.t) return Value::num(static_cast<double>(v.t->list.size()));
			if (v.kind == Value::Str) return Value::num(static_cast<double>(v.s.size()));
			return Value::unknown();
		}
		auto v = this->primary(f);
		if (f.isOp("^")) {
			f.next();
			auto r = this->unary(f);
			if (v.kind == Value::Num && r.kind == Value::Num) return Value::num(std::pow(v.n, r.n));
			return Value::unknown();
		}
		return v;
	}

	Value table(Frame& f) {
		f.next(); // '{'
		auto t = std::make_shared<Table>();
		while (!f.atEnd() && !f.isOp("}")) {
			if (f.peek().kind == Tok::Name && f.isOp("=", 1)) {
				auto key = f.next().text;
				f.next();
				t->map.insert(key, this->expr(f));
			} else if (f.isOp("[")) {
				f.next();
				auto k = this->expr(f);
				f.accept("]");
				f.accept("=");
				auto v = this->expr(f);
				if (k.kind == Value::Str || k.kind == Value::Num) t->map.insert(k.asText(), v);
			} else {
				auto before = f.pos;
				t->list.append(this->expr(f));
				if (f.pos == before) f.next();
			}
			if (!f.accept(",")) f.accept(";");
		}
		f.accept("}");
		Value v;
		v.kind = Value::Tab;
		v.t = t;
		return v;
	}

	Value primary(Frame& f) {
		const auto& t = f.peek();
		if (t.kind == Tok::Num) {
			f.next();
			return Value::num(t.num);
		}
		if (t.kind == Tok::Str) {
			f.next();
			return Value::str(t.text);
		}
		if (t.kind == Tok::Op && t.text == "{") return this->table(f);
		if (t.kind == Tok::Name) {
			if (t.text == "true" || t.text == "false") {
				bool b = t.text == "true";
				f.next();
				return Value::boolean(b);
			}
			if (t.text == "nil") {
				f.next();
				return {};
			}
			if (t.text == "function") {
				f.next();
				return this->parseFunctionValue(f);
			}
		}
		if (t.kind == Tok::Op && t.text == "...") {
			f.next();
			return Value::unknown();
		}
		QString path;
		bool plain = true;
		return this->suffixed(f, &path, &plain, false);
	}

	static Value evalStringMethod(const QString& s, const QString& method, const QList<Value>& args) {
		if (method == "lower") return Value::str(s.toLower());
		if (method == "upper") return Value::str(s.toUpper());
		if (method == "gsub" && args.size() >= 2 && args[0].kind == Value::Str && args[1].kind == Value::Str) {
			auto pat = args[0].s;
			if (pat == "%s+") {
				auto copy = s;
				copy.replace(QRegularExpression("\\s+"), args[1].s);
				return Value::str(copy);
			}
			auto copy = s;
			copy.replace(pat, args[1].s);
			return Value::str(copy);
		}
		if (method == "find" && !args.isEmpty() && args[0].kind == Value::Str) {
			auto idx = s.indexOf(args[0].s);
			return idx >= 0 ? Value::num(static_cast<double>(idx + 1)) : Value();
		}
		if (method == "match" && !args.isEmpty() && args[0].kind == Value::Str) {
			if (args[0].s == "%S") {
				return s.trimmed().isEmpty() ? Value() : Value::str(s.trimmed().left(1));
			}
			return s.contains(args[0].s) ? Value::str(args[0].s) : Value();
		}
		return Value::unknown();
	}

	Value suffixed(
	    Frame& f,
	    QString* path,
	    bool* plain,
	    bool statementLevel,
	    Value* outParent = nullptr,
	    Value* outLastKey = nullptr
	) {
		Value v;
		if (f.isOp("(")) {
			f.next();
			v = this->expr(f);
			f.accept(")");
			*plain = false;
		} else if (f.peek().kind == Tok::Name) {
			auto name = f.next().text;
			*path = name;
			v = this->lookup(f, name);
		} else {
			f.next();
			return Value::unknown();
		}
		for (;;) {
			if (f.isOp(".")) {
				f.next();
				if (f.peek().kind != Tok::Name) break;
				auto key = f.next().text;
				if (outParent) *outParent = v;
				if (outLastKey) *outLastKey = Value::str(key);
				if (*plain) *path += "." + key;
				v = field(v, key);
				continue;
			}
			if (f.isOp("[")) {
				f.next();
				auto k = this->expr(f);
				f.accept("]");
				if (outParent) *outParent = v;
				if (outLastKey) *outLastKey = k;
				*plain = false;
				v = (k.kind == Value::Str || k.kind == Value::Num) ? field(v, k.asText()) : Value::unknown();
				continue;
			}
			if (f.isOp(":")) {
				f.next();
				QString method;
				if (f.peek().kind == Tok::Name) method = f.next().text;
				*plain = false;
				if (outParent) *outParent = Value();
				auto a = this->args(f);
				v = (v.kind == Value::Str) ? evalStringMethod(v.s, method, a) : Value::unknown();
				continue;
			}
			if (f.isOp("(") || f.peek().kind == Tok::Str || f.isOp("{")) {
				auto a = this->args(f);
				if (outParent) *outParent = Value();
				if (v.kind == Value::Func && v.fn) {
					v = this->invokeLuaFunc(v.fn, a);
				} else {
					v = *plain ? this->call(*path, a, f) : Value::unknown();
				}
				*plain = false;
				continue;
			}
			break;
		}
		Q_UNUSED(statementLevel);
		return v;
	}

	QList<Value> args(Frame& f) {
		QList<Value> out;
		if (f.peek().kind == Tok::Str) {
			out.append(Value::str(f.next().text));
			return out;
		}
		if (f.isOp("{")) {
			out.append(this->table(f));
			return out;
		}
		f.next(); // '('
		while (!f.atEnd() && !f.isOp(")")) {
			auto before = f.pos;
			out.append(this->expr(f));
			if (!f.accept(",") && f.pos == before) f.next();
		}
		f.accept(")");
		return out;
	}

	static Value field(const Value& v, const QString& key) {
		if (v.kind == Value::Tab && v.t) {
			if (v.t->map.contains(key)) return v.t->map.value(key);
			bool ok = false;
			auto idx = key.toInt(&ok);
			if (ok && idx >= 1 && idx <= v.t->list.size()) return v.t->list[idx - 1];
			return {};
		}
		if (v.kind == Value::Sym) return Value::sym(v.s + "." + key);
		return Value::unknown();
	}

	static QPair<QString, QString> dspFromAction(const Value& act) {
		if (act.kind == Value::Tab && act.t && act.t->map.contains("_dsp")) {
			return {act.t->map.value("_dsp").asText(), act.t->map.value("_arg").asText()};
		}
		return {};
	}

	static void collectKeyStrings(const Value& v, QStringList& out) {
		if (v.kind == Value::Str && !v.s.trimmed().isEmpty()) {
			out.append(v.s.trimmed());
		} else if (v.kind == Value::Tab && v.t) {
			for (const auto& item: v.t->list) collectKeyStrings(item, out);
		}
	}

	Value call(const QString& path, const QList<Value>& a, Frame& f) {
		auto line = QString("%1:%2").arg(f.file).arg(f.peek().line);
		if (path == "require") {
			if (!a.isEmpty() && a[0].kind == Value::Str) return this->runModule(a[0].s);
			return Value::unknown();
		}
		if (path == "type") {
			if (a.isEmpty()) return Value::str("nil");
			switch (a[0].kind) {
			case Value::Nil: return Value::str("nil");
			case Value::Bool: return Value::str("boolean");
			case Value::Num: return Value::str("number");
			case Value::Str: return Value::str("string");
			case Value::Tab: return Value::str("table");
			case Value::Func: return Value::str("function");
			default: return Value::unknown();
			}
		}
		if (path == "table.insert" && a.size() >= 2 && a[0].kind == Value::Tab && a[0].t) {
			if (a.size() >= 3 && a[1].kind == Value::Num) {
				auto pos = std::clamp<qsizetype>(static_cast<qsizetype>(a[1].n) - 1, 0, a[0].t->list.size());
				a[0].t->list.insert(pos, a[2]);
			} else {
				a[0].t->list.append(a[1]);
			}
			return {};
		}
		if (path == "hl.config") {
			// Skip hl.config inside loops (matches selftest_wm synthetic guard).
			if (this->loopDepth == 0 && !a.isEmpty() && a[0].kind == Value::Tab) {
				mergeInto(this->result.config, toVariant(a[0]).toMap());
			}
			return {};
		}
		if (path == "hl.window_rule") {
			if (!a.isEmpty() && a[0].kind == Value::Tab) {
				auto m = toVariant(a[0]).toMap();
				m.insert("_source", line);
				this->result.windowRules.append(m);
			}
			return {};
		}
		if (path == "hl.workspace_rule") {
			if (!a.isEmpty() && a[0].kind == Value::Tab) this->result.workspaceRules.append(toVariant(a[0]).toMap());
			return {};
		}
		if (path == "hl.curve") {
			if (a.size() >= 2 && a[0].kind == Value::Str && a[1].kind == Value::Tab && a[1].t) {
				auto pts = a[1].t->map.value("points");
				if (pts.kind == Value::Tab && pts.t && pts.t->list.size() >= 2) {
					const auto& p0 = pts.t->list[0];
					const auto& p1 = pts.t->list[1];
					if (p0.kind == Value::Tab && p0.t && p0.t->list.size() >= 2 && p1.kind == Value::Tab && p1.t && p1.t->list.size() >= 2 &&
					    p0.t->list[0].kind == Value::Num && p0.t->list[1].kind == Value::Num && p1.t->list[0].kind == Value::Num &&
					    p1.t->list[1].kind == Value::Num) {
						this->curves.insert(a[0].s.trimmed().toLower(),
						                    QString("%1,%2,%3,%4").arg(p0.t->list[0].n).arg(p0.t->list[1].n).arg(p1.t->list[0].n).arg(p1.t->list[1].n));
					}
				}
			}
			return {};
		}
		if (path == "hl.animation") {
			if (!a.isEmpty() && a[0].kind == Value::Tab && a[0].t) {
				auto opts = toVariant(a[0]).toMap();
				auto leaf = opts.value("leaf").toString().trimmed().toLower();
				QVariantMap animMap = this->result.config.value("animations").toMap();
				if (leaf == "windows" || leaf == "windowsin" || leaf == "global") {
					if (opts.contains("enabled")) animMap.insert("_window_enabled", opts.value("enabled"));
					if (opts.contains("speed")) animMap.insert("_window_speed", opts.value("speed"));
				} else if (leaf == "workspaces" || leaf == "workspacesin") {
					if (opts.contains("enabled")) animMap.insert("_ws_enabled", opts.value("enabled"));
					if (opts.contains("speed")) animMap.insert("_ws_speed", opts.value("speed"));
					if (opts.contains("style")) animMap.insert("_ws_style", opts.value("style"));
					if (opts.contains("bezier")) {
						auto bn = opts.value("bezier").toString().trimmed().toLower();
						static const QHash<QString, QString> builtinCurves {
						    {"standard", "0.2,0,0,1"}, {"menu_decel", "0.05,0.7,0.1,1"}, {"emphasizeddecel", "0.05,0.7,0.1,1"},
						    {"emphasized_decel", "0.05,0.7,0.1,1"}, {"default", "0.05,0.9,0.1,1"}, {"linear", "0,0,1,1"}};
						auto cstr = this->curves.value(bn, builtinCurves.value(bn));
						if (!cstr.isEmpty()) animMap.insert("_ws_bezier", cstr);
					}
				}
				this->result.config.insert("animations", animMap);
			}
			return {};
		}
		// Hyprland Lua dispatcher constructors (`hl.dsp.*`)
		if (path.startsWith("hl.dsp.")) {
			const auto fn = path.mid(7);
			const QVariantMap opts = (!a.isEmpty() && a[0].kind == Value::Tab) ? toVariant(a[0]).toMap() : QVariantMap {};
			const QString single = (!a.isEmpty() && a[0].kind == Value::Str) ? a[0].s : QString();
			if (fn == "global") return makeDspValue("global", single);
			if (fn == "exec_cmd" || fn == "exec" || fn == "exec_raw") {
				return makeDspValue("exec", single.isEmpty() ? opts.value("cmd").toString() : single);
			}
			if (fn == "focus") {
				if (opts.contains("direction")) return makeDspValue("movefocus", opts.value("direction").toString());
				if (opts.contains("workspace")) return makeDspValue("workspace", opts.value("workspace").toString());
				if (opts.contains("monitor")) return makeDspValue("focusmonitor", opts.value("monitor").toString());
				if (opts.contains("window")) return makeDspValue("focuswindow", opts.value("window").toString());
			}
			if (fn == "focusmonitor") {
				return makeDspValue("focusmonitor", single.isEmpty() ? opts.value("monitor").toString() : single);
			}
			if (fn == "window.move") {
				if (opts.contains("direction")) return makeDspValue("movewindow", opts.value("direction").toString());
				if (opts.contains("monitor")) {
					const auto mon = opts.value("monitor").toString().trimmed();
					return makeDspValue("movewindow", mon.startsWith("mon:", Qt::CaseInsensitive) ? mon : "mon:" + mon);
				}
				if (opts.contains("workspace")) {
					const bool follow = opts.value("follow", true).toBool();
					return makeDspValue(follow ? "movetoworkspace" : "movetoworkspacesilent", opts.value("workspace").toString());
				}
			}
			if (fn == "movecurrentworkspacetomonitor" || fn == "workspace.move") {
				return makeDspValue("movecurrentworkspacetomonitor", single.isEmpty() ? opts.value("monitor").toString() : single);
			}
			if (fn == "swapactiveworkspaces") {
				QString arg = single;
				if (arg.isEmpty()) arg = (opts.value("m1").toString() + " " + opts.value("m2").toString()).trimmed();
				return makeDspValue("swapactiveworkspaces", arg);
			}
			if (fn == "window.swap" && opts.contains("direction")) return makeDspValue("swapwindow", opts.value("direction").toString());
			if (fn == "window.close" || fn == "window.kill") return makeDspValue("killactive", opts.value("window").toString());
			if (fn == "window.float") {
				const auto act = opts.value("action", single).toString().toLower();
				if (act == "on" || act == "enable" || act == "true") return makeDspValue("setfloating", opts.value("window").toString());
				if (act == "off" || act == "disable" || act == "false") return makeDspValue("settiled", opts.value("window").toString());
				return makeDspValue("togglefloating", opts.value("window").toString());
			}
			if (fn == "window.fullscreen" || fn == "window.maximize") {
				const auto mode = opts.value("mode", single).toString().toLower();
				return makeDspValue("fullscreen", (fn == "window.maximize" || mode == "maximized" || mode == "maximize" || mode == "1") ? "1" : "0");
			}
			if (fn == "window.center") return makeDspValue("centerwindow", {});
			if (fn == "window.pseudo") return makeDspValue("pseudo", opts.value("window").toString());
			if (fn == "window.toggle_split" || fn == "window.togglesplit") return makeDspValue("togglesplit", {});
			if (fn == "window.resize" && (opts.contains("x") || opts.contains("y"))) {
				return makeDspValue("resizeactive", opts.value("x", "0").toString() + " " + opts.value("y", "0").toString());
			}
			if (fn == "layout") {
				return makeDspValue("layoutmsg", single.isEmpty() ? opts.value("message", opts.value("msg")).toString() : single);
			}
			return Value::unknown(path);
		}
		if (path == "hl.dispatch" && !a.isEmpty() && this->dispatchSink) {
			auto [dsp, arg] = dspFromAction(a[0]);
			if (!dsp.isEmpty()) this->dispatchSink->append({dsp, arg});
			return {};
		}
		if (path == "hl.bind" && a.size() >= 2) {
			QStringList keys;
			collectKeyStrings(a[0], keys);
			QString desc;
			if (a.size() >= 3 && a[2].kind == Value::Tab && a[2].t) {
				desc = a[2].t->map.value("description").asText();
			}
			QList<QPair<QString, QString>> actions;
			auto direct = dspFromAction(a[1]);
			if (!direct.first.isEmpty()) {
				actions.append(direct);
			} else if (a[1].kind == Value::Func && a[1].fn) {
				this->invokeLuaFunc(a[1].fn, {}, &actions);
			}
			for (const auto& k: keys) {
				for (const auto& [dsp, arg]: actions) {
					this->result.binds.append({
					    .keys = k,
					    .dispatcher = dsp,
					    .arg = arg,
					    .description = desc,
					    .source = line,
					});
				}
			}
			return {};
		}
		if (path == "workspace_in_group" && !a.isEmpty() && a[0].kind == Value::Num) {
			return Value::num(a[0].n);
		}
		if (path == "tagged_rule" && a.size() >= 2 && a[0].kind == Value::Str && a[1].kind == Value::Tab) {
			auto field = a.size() >= 3 && a[2].kind == Value::Str ? a[2].s : QString();
			for (const auto& m: a[1].t->list) {
				QVariantMap match;
				if (!field.isEmpty() && m.kind == Value::Str) match.insert(field, m.s);
				else if (m.kind == Value::Tab) match = toVariant(m).toMap();
				else continue;
				match.insert("_source", line);
				this->tagMatches[a[0].s].append(match);
			}
			return {};
		}
		if (path == "create_tag" && a.size() >= 2 && a[0].kind == Value::Str && a[1].kind == Value::Tab) {
			this->tagRules.insert(a[0].s, toVariant(a[1]).toMap());
			return {};
		}
		if (path == "math.min" || path == "math.max") {
			double r = path == "math.min" ? 1e300 : -1e300;
			for (const auto& v: a) {
				if (v.kind != Value::Num) return Value::unknown();
				r = path == "math.min" ? std::min(r, v.n) : std::max(r, v.n);
			}
			return a.isEmpty() ? Value::unknown() : Value::num(r);
		}
		if (path == "tostring" && !a.isEmpty()) return Value::str(a[0].asText());
		return Value::unknown(path);
	}

	const FileSet& files;
	QHash<QString, Value> modules;
	QHash<QString, Value> globals;
	QHash<QString, QString> curves;
	QList<Frame*> frames;
	QList<QPair<QString, QString>>* dispatchSink = nullptr;
	int depth = 0;
	int loopDepth = 0;
};

} // namespace

LuaResult evalHyprLua(const FileSet& files, const QString& entry) {
	LuaEval ev(files);
	if (!files.contains(entry)) {
		ev.result.errors << "no " + entry;
		return ev.result;
	}
	ev.runFile(entry);
	for (auto it = ev.tagRules.begin(); it != ev.tagRules.end(); ++it) {
		const auto& rule = it.value();
		bool fl = rule.value("float").toBool();
		bool tile = rule.value("tile").toBool();
		if (!fl && !tile) continue;
		for (const auto& m: ev.tagMatches.value(it.key())) {
			QVariantMap r;
			auto match = m;
			auto src = match.take("_source");
			r.insert("match", match);
			r.insert(fl ? "float" : "tile", true);
			r.insert("_source", src);
			r.insert("_tag", it.key());
			ev.result.windowRules.append(r);
		}
	}
	return ev.result;
}

// ---- classic hyprland.conf ----------------------------------------------------------------
ConfResult parseHyprConf(const FileSet& files, const QString& entry) {
	ConfResult out;
	QHash<QString, QString> vars;
	QHash<QString, QString> curves;
	vars.insert("HOME", desktop::homeDir());
	QSet<QString> seen;
	QString currentSubmap;

	auto resolveSourceTargets = [&](const QString& currentFile, QString rawPattern) -> QStringList {
		rawPattern = rawPattern.trimmed();
		if (rawPattern.startsWith('"') && rawPattern.endsWith('"') && rawPattern.size() >= 2) {
			rawPattern = rawPattern.mid(1, rawPattern.size() - 2);
		}
		rawPattern = QDir::fromNativeSeparators(rawPattern);
		const auto home = desktop::homeDir();
		if (rawPattern.startsWith("~/")) rawPattern = home + rawPattern.mid(1);
		if (!home.isEmpty() && rawPattern.startsWith(home + "/.config/hypr/")) {
			rawPattern = rawPattern.mid((home + "/.config/hypr/").size());
		}
		rawPattern.replace("~/.config/hypr/", "");
		if (rawPattern.startsWith("./")) rawPattern = rawPattern.mid(2);

		const auto curDir = QFileInfo(currentFile).path();
		QString rel = rawPattern;
		if (!files.contains(rel) && curDir != "." && !curDir.isEmpty() && !rel.startsWith(curDir + "/")) {
			const auto candidate = QDir::cleanPath(curDir + "/" + rel);
			if (files.contains(candidate) || rel.contains('*') || rel.contains('?')) rel = candidate;
		}
		rel = QDir::cleanPath(rel);

		if (rel.contains('*') || rel.contains('?')) {
			const QRegularExpression globRe(
			    QRegularExpression::wildcardToRegularExpression(rel, QRegularExpression::UnanchoredWildcardConversion),
			    QRegularExpression::CaseInsensitiveOption
			);
			QStringList matches;
			for (auto it = files.constBegin(); it != files.constEnd(); ++it) {
				if (globRe.match(it.key()).capturedLength() == it.key().length()) matches.append(it.key());
			}
			matches.sort(Qt::CaseInsensitive);
			return matches;
		}
		return {rel};
	};

	std::function<void(const QString&)> parseFile = [&](const QString& path) {
		if (seen.contains(path) || !files.contains(path)) return;
		seen.insert(path);
		QStringList section;
		QMap<QString, QString> blockWindowRule;
		const auto lines = files.value(path).split('\n');
		int lineNo = 0;
		for (auto line: lines) {
			++lineNo;
			// Comments: '#' outside of "##" escapes.
			auto hash = line.indexOf('#');
			while (hash >= 0 && hash + 1 < line.size() && line[hash + 1] == '#') hash = line.indexOf('#', hash + 2);
			if (hash >= 0) line = line.left(hash);
			line.replace("##", "#");
			line = line.trimmed();
			if (line.isEmpty()) continue;
			if (line == "}") {
				if (!section.isEmpty()) {
					const auto closed = section.takeLast();
					// Hyprland 0.53+ block `windowrule { match:class = ...; float = true }`
					if (closed == "windowrule" && section.isEmpty() && !blockWindowRule.isEmpty()) {
						QStringList tokens;
						for (auto bit = blockWindowRule.begin(); bit != blockWindowRule.end(); ++bit) {
							const auto k = bit.key().toLower();
							const auto v = bit.value().trimmed();
							if ((k == "float" || k == "floating") && (v.isEmpty() || v == "true" || v == "1" || v == "on" || v == "yes")) tokens << "float on";
							else if (k == "tile" && (v.isEmpty() || v == "true" || v == "1" || v == "on" || v == "yes")) tokens << "tile on";
							else if (k == "center" && (v.isEmpty() || v == "true" || v == "1" || v == "on")) tokens << "center on";
							else if (k == "fullscreen" && (v.isEmpty() || v == "true" || v == "1" || v == "on")) tokens << "fullscreen on";
							else if (k == "workspace") tokens << ("workspace " + v);
							else if (k == "size") tokens << ("size " + v);
							else if (k == "move") tokens << ("move " + v);
							else if (k == "class" || k == "match.class" || k == "match:class") tokens << ("class:" + v);
							else if (k == "title" || k == "match.title" || k == "match:title") tokens << ("title:" + v);
							else if (k == "initialclass" || k == "initial_class" || k == "match.initial_class" || k == "match:initial_class") tokens << ("initialclass:" + v);
							else if (k == "initialtitle" || k == "initial_title" || k == "match.initial_title" || k == "match:initial_title") tokens << ("initialtitle:" + v);
						}
						if (!tokens.isEmpty()) out.windowRules.append(tokens.join(", "));
						blockWindowRule.clear();
					}
				}
				continue;
			}
			if (line.endsWith('{')) {
				auto name = line.chopped(1).trimmed().toLower();
				section.append(name);
				if (name == "windowrule" && section.size() == 1) blockWindowRule.clear();
				continue;
			}
			auto eq = line.indexOf('=');
			if (eq < 0) continue;
			auto key = line.left(eq).trimmed();
			auto value = expandDollarVars(line.mid(eq + 1).trimmed(), vars);

			if (key.startsWith('$')) {
				vars.insert(key.mid(1).trimmed(), value);
				continue;
			}
			if (section.size() == 1 && section.first() == "windowrule") {
				blockWindowRule.insert(key.toLower(), value);
				continue;
			}
			if (section.size() == 2 && section[0] == "windowrule" && section[1] == "match") {
				blockWindowRule.insert("match." + key.toLower(), value);
				continue;
			}
			if (section.isEmpty() && key.compare("source", Qt::CaseInsensitive) == 0) {
				for (const auto& target: resolveSourceTargets(path, value)) {
					parseFile(target);
				}
				continue;
			}
			if (section.isEmpty() && key.compare("submap", Qt::CaseInsensitive) == 0) {
				auto sm = value.trimmed();
				currentSubmap = (sm.isEmpty() || sm.compare("reset", Qt::CaseInsensitive) == 0) ? QString() : sm;
				continue;
			}

			auto full = (section.isEmpty() ? QString() : section.join('.') + ".") + key.toLower();
			full.replace(':', '.');
			if (full == "windowrule" || full == "windowrulev2") {
				out.windowRules.append(value);
				continue;
			}
			if (full == "workspace") {
				out.workspaceRules.append(value);
				continue;
			}
			if (full == "unbind") {
				const auto parts = splitTopLevelCommas(value);
				if (parts.size() >= 2) {
					const auto rawKeys = parts[0] + ", " + parts[1];
					const auto chord = desktop::hyprKeysToChord(rawKeys);
					if (!chord.isEmpty()) {
						out.unbinds.append(chord);
						for (qsizetype bi = out.binds.size() - 1; bi >= 0; --bi) {
							if (desktop::hyprKeysToChord(out.binds[bi].keys) == chord) out.binds.removeAt(bi);
						}
					}
				}
				continue;
			}
			if (section.isEmpty() && full.startsWith("bind")) {
				if (!currentSubmap.isEmpty() || full.contains('m')) continue; // skip non-default submaps and mouse binds
				const bool hasDesc = full.mid(4).contains('d'); // bindd, binddl, bindde, ...
				const auto parts = splitTopLevelCommas(value);
				const int minParts = hasDesc ? 4 : 3;
				if (parts.size() >= minParts) {
					HyprBind b;
					b.keys = parts[0] + ", " + parts[1];
					if (hasDesc) {
						b.description = parts[2];
						b.dispatcher = parts[3].trimmed().toLower();
						b.arg = parts.size() > 4 ? parts.mid(4).join(", ").trimmed() : QString();
					} else {
						b.dispatcher = parts[2].trimmed().toLower();
						b.arg = parts.size() > 3 ? parts.mid(3).join(", ").trimmed() : QString();
					}
					b.source = QString("%1:%2").arg(path).arg(lineNo);
					out.binds.append(b);
				}
				continue;
			}
			if ((full == "bezier" || full == "animations.bezier")) {
				const auto parts = splitTopLevelCommas(value);
				if (parts.size() >= 5) {
					curves.insert(parts[0].trimmed().toLower(),
					              QString("%1,%2,%3,%4").arg(parts[1].trimmed(), parts[2].trimmed(), parts[3].trimmed(), parts[4].trimmed()));
				}
				continue;
			}
			if ((full == "animation" || full == "animations.animation")) {
				const auto parts = splitTopLevelCommas(value);
				if (parts.size() >= 3) {
					const auto animName = parts[0].toLower();
					if (animName == "windows" || animName == "windowsin" || animName == "global") {
						out.values.insert("animations._window_enabled", parts[1]);
						out.values.insert("animations._window_speed", parts[2]);
					} else if (animName == "workspaces" || animName == "workspacesin") {
						out.values.insert("animations._ws_enabled", parts[1]);
						out.values.insert("animations._ws_speed", parts[2]);
						if (parts.size() >= 4) {
							const auto bn = parts[3].trimmed().toLower();
							if (curves.contains(bn)) out.values.insert("animations._ws_bezier", curves.value(bn));
						}
						if (parts.size() >= 5 && !parts[4].trimmed().isEmpty()) {
							out.values.insert("animations._ws_style", parts[4].trimmed());
						}
					}
				}
				continue;
			}
			out.values.insert(full, value);
		}
	};
	parseFile(entry);
	return out;
}

// ---- mapping onto TilingConfig ------------------------------------------------------------
namespace {

void flatten(const QVariantMap& m, const QString& prefix, QMap<QString, QString>& out) {
	for (auto it = m.begin(); it != m.end(); ++it) {
		auto key = prefix.isEmpty() ? it.key() : prefix + "." + it.key();
		if (it.value().typeId() == QMetaType::QVariantMap) flatten(it.value().toMap(), key, out);
		else if (it.value().typeId() == QMetaType::QVariantList) {
			QStringList parts;
			for (const auto& v: it.value().toList()) parts << v.toString();
			out.insert(key, parts.join(','));
		} else if (it.value().isValid()) {
			auto v = it.value();
			if (v.typeId() == QMetaType::Double) {
				auto d = v.toDouble();
				out.insert(key, std::floor(d) == d ? QString::number(static_cast<qlonglong>(d)) : QString::number(d));
			} else {
				out.insert(key, v.toString());
			}
		}
	}
}

bool parseInsets(const QString& text, Insets* out) {
	auto parts = text.split(QRegularExpression("[,\\s]+"), Qt::SkipEmptyParts);
	QList<int> v;
	for (const auto& p: parts) {
		bool ok = false;
		auto n = p.toDouble(&ok);
		if (!ok) return false;
		v.append(static_cast<int>(std::lround(n)));
	}
	if (v.isEmpty()) return false;
	if (v.size() == 1) *out = Insets::all(v[0]);
	else if (v.size() == 2) *out = {v[1], v[0], v[1], v[0]};
	else if (v.size() == 3) *out = {v[1], v[0], v[1], v[2]};
	else *out = {v[3], v[0], v[1], v[2]};
	return true;
}

bool truthy(const QString& v) {
	auto t = v.trimmed().toLower();
	return t == "true" || t == "1" || t == "yes" || t == "on";
}

void applyValues(const QMap<QString, QString>& v, TilingConfig& cfg, const QString& from, bool generatedColours) {
	auto has = [&](const char* k) { return v.contains(QLatin1String(k)); };
	auto val = [&](const char* k) { return v.value(QLatin1String(k)); };
	auto num = [&](const char* k, double* out) {
		bool ok = false;
		auto d = val(k).toDouble(&ok);
		if (ok) *out = d;
		return ok;
	};
	double d = 0;
	if (has("general.layout")) {
		auto l = val("general.layout").trimmed().toLower();
		if (l == "dwindle" || l == "master") cfg.layout.layout = l;
		else cfg.notes << QString("layout \"%1\" (%2) is not available; using dwindle").arg(l, from);
	}
	if (has("general.gaps_in")) parseInsets(val("general.gaps_in"), &cfg.layout.gapsIn);
	if (has("general.gaps_out")) parseInsets(val("general.gaps_out"), &cfg.layout.gapsOut);
	if (num("general.gaps_workspaces", &d)) cfg.workspaceGap = std::clamp(static_cast<int>(std::lround(d)), 0, 200);
	if (num("general.border_size", &d)) cfg.borderSize = static_cast<int>(d);
	auto colour = [&](const char* key, ColourSpec* out, const char* schemeKey) {
		if (!has(key)) return;
		auto spec = parseColour(val(key));
		if (!spec.valid()) return;
		if (generatedColours && spec.literal.isValid()) {
			spec.alpha = spec.literal.alpha();
			spec.literal = QColor();
			spec.schemeKey = schemeKey;
		}
		*out = spec;
	};
	colour("general.col.active_border", &cfg.activeBorder, "primary");
	colour("general.col.inactive_border", &cfg.inactiveBorder, "outline_variant");
	if (num("decoration.rounding", &d)) cfg.rounding = static_cast<int>(d);
	if (has("dwindle.preserve_split")) cfg.layout.preserveSplit = truthy(val("dwindle.preserve_split"));
	if (num("dwindle.default_split_ratio", &d)) cfg.layout.defaultSplitRatio = std::clamp(d, 0.1, 1.9);
	if (num("dwindle.split_width_multiplier", &d)) cfg.layout.splitWidthMultiplier = d;
	if (num("master.mfact", &d)) cfg.layout.mfact = d;
	if (has("master.orientation")) cfg.layout.orientation = val("master.orientation").trimmed().toLower();
	if (has("master.new_status")) cfg.layout.newStatus = val("master.new_status").trimmed().toLower();
	if (has("master.new_on_top")) cfg.layout.newOnTop = truthy(val("master.new_on_top"));
	if (has("animations.enabled")) {
		cfg.animations = truthy(val("animations.enabled"));
		if (!cfg.animations) cfg.workspaceAnimations = false;
	}
	if (has("animations._window_enabled") && !truthy(val("animations._window_enabled"))) cfg.animations = false;
	if (num("animations._window_speed", &d) && d > 0) cfg.animationMs = std::clamp(static_cast<int>(std::lround(d * 100.0)), 50, 1000);
	if (has("animations._ws_enabled")) cfg.workspaceAnimations = truthy(val("animations._ws_enabled"));
	if (num("animations._ws_speed", &d) && d > 0) cfg.workspaceAnimMs = std::clamp(static_cast<int>(std::lround(d * 48.0)), 120, 650);
	if (has("animations._ws_style") && !val("animations._ws_style").trimmed().isEmpty()) {
		cfg.workspaceAnimStyle = val("animations._ws_style").trimmed().toLower();
	}
	if (has("animations._ws_bezier")) {
		const auto bp = val("animations._ws_bezier").split(',');
		if (bp.size() == 4) {
			bool ok0 = false, ok1 = false, ok2 = false, ok3 = false;
			double b0 = bp[0].toDouble(&ok0), b1 = bp[1].toDouble(&ok1), b2 = bp[2].toDouble(&ok2), b3 = bp[3].toDouble(&ok3);
			if (ok0 && ok1 && ok2 && ok3) cfg.workspaceBezier = {b0, b1, b2, b3};
		}
	}
	if (has("input.follow_mouse")) {
		if (num("input.follow_mouse", &d)) cfg.followMouse = static_cast<int>(d);
		else cfg.followMouse = truthy(val("input.follow_mouse")) ? 1 : 0;
	}
}

QString unanchor(QString re) { return re.trimmed(); }

void addRule(TilingConfig& cfg, WindowRule r) {
	r.classRe = unanchor(r.classRe);
	r.titleRe = unanchor(r.titleRe);
	if (r.classRe.isEmpty() && r.titleRe.isEmpty()) return;
	cfg.rules.append(std::move(r));
}

void addRule(TilingConfig& cfg, const QString& cls, const QString& title, bool fl, const QString& src) {
	WindowRule r;
	r.classRe = cls;
	r.titleRe = title;
	r.floatIt = fl;
	r.hasFloatDecision = true;
	r.source = src;
	addRule(cfg, std::move(r));
}

void applyWorkspaceRule(const QString& ws, const QString& gapsOut, TilingConfig& cfg) {
	if (!(ws.startsWith("w[tv1]") || ws.startsWith("w[t1]"))) return;
	bool ok = false;
	auto v = gapsOut.trimmed().toDouble(&ok);
	if (ok) cfg.layout.singleGapsOut = static_cast<int>(v);
}

void applyParsedBinds(const QList<HyprBind>& binds, TilingConfig& cfg) {
	static const QSet<QString> wmDispatchers {
	    "movefocus", "movewindow", "swapwindow", "focusmonitor", "movecurrentworkspacetomonitor", "swapactiveworkspaces",
	    "workspace", "movetoworkspace", "movetoworkspacesilent",
	    "killactive", "closewindow", "killwindow", "focuswindow", "togglefloating", "setfloating", "settiled",
	    "fullscreen", "fullscreenstate", "pseudo", "togglesplit", "swapsplit", "splitratio", "layoutmsg",
	    "resizeactive", "moveactive", "centerwindow"
	};
	for (const auto& b: binds) {
		cfg.rawBinds.append(b);
		const auto dsp = b.dispatcher.toLower();
		if (dsp == "global") continue; // handled by GlobalShortcut
		if (dsp == "exec" || dsp == "execr") {
			// Skip shell IPC / daemon commands (handled by GlobalShortcut IpcBindings or the shell itself);
			// bind genuine user app launches (`bind = SUPER, Return, exec, kitty`).
			if (b.arg.contains("qs ") || b.arg.contains("quickshell") || b.arg.contains("caelestia ")
			    || b.arg.contains("wpctl") || b.arg.contains("playerctl") || b.arg.contains("brightnessctl")
			    || b.arg.contains("wl-copy") || b.arg.contains("cliphist") || b.arg.contains("grim")
			    || b.arg.contains("hyprshot") || b.arg.contains("slurp") || b.arg.contains("killall")
			    || b.arg.contains("pkill") || b.arg.contains("notify-send"))
			{
				continue;
			}
		} else if (!wmDispatchers.contains(dsp)) {
			continue;
		}
		const auto chord = desktop::hyprKeysToChord(b.keys);
		if (chord.isEmpty() || chord == "Win" || chord == "Win:hold") continue;
		const QString cmd = b.arg.isEmpty() ? dsp : (dsp + " " + b.arg);
		auto& list = cfg.binds[cmd];
		if (!list.contains(chord)) list.append(chord);
	}
}

// Register callback in desktop::hyprShortcutReader so GlobalShortcut can load `.config/hypr` binds!
const bool gHyprShortcutHookRegistered = [] {
	desktop::hyprDirShortcutExtractor() = [](const QString& hyprDir) -> desktop::ShortcutMap {
		if (hyprDir.isEmpty() || !QFileInfo(hyprDir).isDir()) return {};
		return extractHyprShortcutBinds(loadFileSet(hyprDir));
	};
	return true;
}();

} // namespace

QMap<QString, QStringList> extractHyprShortcutBinds(const FileSet& files) {
	Q_UNUSED(gHyprShortcutHookRegistered);
	QList<HyprBind> binds;
	if (files.contains("hyprland.lua")) {
		binds = evalHyprLua(files, "hyprland.lua").binds;
	} else if (files.contains("hyprland.conf")) {
		binds = parseHyprConf(files, "hyprland.conf").binds;
	}
	QMap<QString, QStringList> out;
	static const QRegularExpression qsIpcRe(R"(\b(?:qs|quickshell)\b(?:[^|;&]*?\s)?ipc\s+call\s+([\w.-]+)\s+([\w.-]+)(?:\s+([\w.-]+))?)");
	for (const auto& b: binds) {
		const auto chord = desktop::hyprKeysToChord(b.keys);
		if (chord.isEmpty()) continue;
		QString targetKey;
		if (b.dispatcher == "global" && !b.arg.trimmed().isEmpty()) {
			targetKey = b.arg.trimmed();
			if (!targetKey.contains(':')) targetKey = "quickshell:" + targetKey;
		} else if (b.dispatcher == "exec" || b.dispatcher == "execr") {
			auto m = qsIpcRe.match(b.arg);
			if (m.hasMatch() && m.captured(1) != "TEST_ALIVE") {
				targetKey = "ipc:" + m.captured(1) + " " + m.captured(2);
				if (!m.captured(3).isEmpty()) targetKey += " " + m.captured(3);
			}
		}
		if (targetKey.isEmpty()) continue;
		auto& list = out[targetKey];
		if (!list.contains(chord)) list.append(chord);
	}
	return out;
}

bool applyHyprConfig(const FileSet& files, TilingConfig& cfg) {
	if (files.contains("hyprland.lua")) {
		auto lua = evalHyprLua(files, "hyprland.lua");
		QMap<QString, QString> flat;
		flatten(lua.config, {}, flat);
		bool generated = false;
		for (auto it = files.begin(); it != files.end(); ++it) {
			if (QFileInfo(it.key()).fileName().compare("colors.lua", Qt::CaseInsensitive) == 0 && it.value().contains("active_border"))
				generated = true;
		}
		applyValues(flat, cfg, "hyprland.lua", generated);
		for (const auto& r: lua.windowRules) {
			bool fl = r.value("float").toBool();
			bool tile = r.value("tile").toBool();
			if (!fl && !tile) continue;
			auto match = r.value("match").toMap();
			auto cls = match.value("class", match.value("initial_class")).toString();
			auto title = match.value("title", match.value("initial_title")).toString();
			// Skip rules with no class or title selector (e.g. `{ xwayland = true }` or `{ float = 0 }`).
			if (cls.isEmpty() && title.isEmpty()) continue;
			WindowRule wr;
			wr.classRe = cls;
			wr.titleRe = title;
			wr.floatIt = fl;
			wr.hasFloatDecision = true;
			wr.center = r.value("center").toBool();
			wr.fullscreen = r.value("fullscreen").toBool();
			if (r.contains("workspace")) wr.workspace = r.value("workspace").toInt();
			wr.source = r.value("_source").toString();
			addRule(cfg, std::move(wr));
		}
		for (const auto& w: lua.workspaceRules)
			if (w.contains("gaps_out")) applyWorkspaceRule(w.value("workspace").toString(), w.value("gaps_out").toString(), cfg);
		applyParsedBinds(lua.binds, cfg);
		cfg.sources << "hyprland.lua";
		for (const auto& e: lua.errors) cfg.notes << e;
		return true;
	}
	if (files.contains("hyprland.conf")) {
		auto conf = parseHyprConf(files, "hyprland.conf");
		applyValues(conf.values, cfg, "hyprland.conf", false);
		for (const auto& line: conf.windowRules) {
			auto parts = splitTopLevelCommas(line);
			bool fl = false, tile = false, center = false, fullscreen = false;
			int ws = 0;
			bool wsSilent = false;
			QString cls, title, sizeSpec, moveSpec;
			for (auto p: parts) {
				p = p.trimmed();
				auto low = p.toLower();
				if (low == "float" || low == "float on" || low == "float true" || low == "float 1") fl = true;
				else if (low == "tile" || low == "tile on" || low == "tile true" || low == "tile 1") tile = true;
				else if (low == "center" || low == "center on" || low == "center 1") center = true;
				else if (low == "fullscreen" || low == "fullscreen on" || low == "fullscreen 1") fullscreen = true;
				else if (low.startsWith("workspace ")) {
					auto wpart = p.mid(10).trimmed();
					wsSilent = wpart.contains("silent", Qt::CaseInsensitive);
					ws = wpart.section(' ', 0, 0).toInt();
				} else if (low.startsWith("size ")) sizeSpec = p.mid(5).trimmed();
				else if (low.startsWith("move ")) moveSpec = p.mid(5).trimmed();
				else if (low.startsWith("class:")) cls = p.mid(6).trimmed();
				else if (low.startsWith("title:")) title = p.mid(6).trimmed();
				else if (low.startsWith("initialclass:")) cls = p.mid(13).trimmed();
				else if (low.startsWith("initialtitle:")) title = p.mid(13).trimmed();
				else if (low.startsWith("match:class ")) cls = p.mid(12).trimmed();
				else if (low.startsWith("match:title ")) title = p.mid(12).trimmed();
				else if (low.startsWith("match:initial_class ")) cls = p.mid(20).trimmed();
				else if (low.startsWith("match:initial_title ")) title = p.mid(20).trimmed();
			}
			// windowrule v1: "float, ^(pavucontrol)$"
			if ((fl || tile || center || fullscreen || ws > 0) && cls.isEmpty() && title.isEmpty() && parts.size() == 2) {
				cls = parts[1].trimmed();
			}
			if (fl || tile) {
				WindowRule wr;
				wr.classRe = cls;
				wr.titleRe = title;
				wr.floatIt = fl;
				wr.hasFloatDecision = true;
				wr.center = center;
				wr.fullscreen = fullscreen;
				wr.workspace = ws;
				wr.workspaceSilent = wsSilent;
				wr.sizeSpec = sizeSpec;
				wr.moveSpec = moveSpec;
				wr.source = "hyprland.conf";
				addRule(cfg, std::move(wr));
			}
		}
		for (const auto& w: conf.workspaceRules) {
			auto parts = splitTopLevelCommas(w);
			for (const auto& p: parts.mid(1)) {
				auto kv = p.trimmed();
				if (kv.startsWith("gapsout:")) applyWorkspaceRule(parts[0].trimmed(), kv.mid(8), cfg);
			}
		}
		applyParsedBinds(conf.binds, cfg);
		cfg.sources << "hyprland.conf";
		return true;
	}
	return false;
}

FileSet loadFileSet(const QString& dir) {
	FileSet out;
	QDirIterator it(dir, {"*.lua", "*.conf"}, QDir::Files, QDirIterator::Subdirectories);
	qint64 total = 0;
	QDir base(dir);
	while (it.hasNext() && out.size() < 400 && total < 4 * 1024 * 1024) {
		auto path = it.next();
		QFile f(path);
		if (!f.open(QFile::ReadOnly)) continue;
		auto data = f.read(512 * 1024);
		total += data.size();
		out.insert(base.relativeFilePath(path), QString::fromUtf8(data));
	}
	return out;
}

// ---- tiling.json --------------------------------------------------------------------------
void applyTilingJson(const QJsonObject& o, TilingConfig& cfg) {
	auto insets = [](const QJsonValue& v, Insets* out) {
		if (v.isDouble()) *out = Insets::all(v.toInt());
		else if (v.isArray()) {
			QStringList parts;
			for (const auto& x: v.toArray()) parts << QString::number(x.toInt());
			parseInsets(parts.join(','), out);
		} else if (v.isString()) parseInsets(v.toString(), out);
	};
	if (o.contains("layout")) {
		auto l = o.value("layout").toString().toLower();
		if (l == "dwindle" || l == "master") cfg.layout.layout = l;
	}
	if (o.contains("gapsIn")) insets(o.value("gapsIn"), &cfg.layout.gapsIn);
	if (o.contains("gapsOut")) insets(o.value("gapsOut"), &cfg.layout.gapsOut);
	if (o.contains("singleWindowGapsOut")) cfg.layout.singleGapsOut = o.value("singleWindowGapsOut").toInt(-1);
	if (o.contains("borderSize")) cfg.borderSize = o.value("borderSize").toInt(cfg.borderSize);
	if (o.contains("rounding")) cfg.rounding = o.value("rounding").toInt(cfg.rounding);
	if (o.contains("corners")) cfg.corners = o.value("corners").toString().toLower();
	if (o.contains("activeBorder")) {
		auto s = o.value("activeBorder").toString();
		cfg.activeBorder = s == "none" ? ColourSpec {QColor(0, 0, 0, 0), {}, 0} : parseColour(s);
	}
	if (o.contains("inactiveBorder")) {
		auto s = o.value("inactiveBorder").toString();
		cfg.inactiveBorder = s == "none" ? ColourSpec {QColor(0, 0, 0, 0), {}, 0} : parseColour(s);
	}
	if (o.contains("animations")) cfg.animations = o.value("animations").toBool(cfg.animations);
	if (o.contains("animationMs")) cfg.animationMs = std::clamp(o.value("animationMs").toInt(cfg.animationMs), 0, 1000);
	for (const char* k: {"desktopSwitchAnimation", "workspaceAnimations"}) {
		if (o.contains(QLatin1String(k)) && o.value(QLatin1String(k)).isBool())
			cfg.workspaceAnimations = o.value(QLatin1String(k)).toBool(cfg.workspaceAnimations);
	}
	if (o.contains("workspaceAnimationMs")) cfg.workspaceAnimMs = std::clamp(o.value("workspaceAnimationMs").toInt(cfg.workspaceAnimMs), 100, 800);
	if (o.contains("workspaceAnimationStyle")) cfg.workspaceAnimStyle = o.value("workspaceAnimationStyle").toString(cfg.workspaceAnimStyle).toLower();
	if (o.contains("workspaceGap")) cfg.workspaceGap = std::clamp(o.value("workspaceGap").toInt(cfg.workspaceGap), 0, 200);
	if (o.contains("preserveSplit")) cfg.layout.preserveSplit = o.value("preserveSplit").toBool();
	if (o.contains("mfact")) cfg.layout.mfact = o.value("mfact").toDouble(cfg.layout.mfact);
	if (o.contains("orientation")) cfg.layout.orientation = o.value("orientation").toString().toLower();
	if (o.contains("newStatus")) cfg.layout.newStatus = o.value("newStatus").toString().toLower();
	if (o.contains("keybinds")) cfg.keybinds = o.value("keybinds").toBool(true);
	if (o.contains("mouse")) cfg.mouse = o.value("mouse").toBool(true);
	for (const char* k: {"followMouse", "follow_mouse"}) {
		auto v = o.value(QLatin1String(k));
		if (v.isBool()) cfg.followMouse = v.toBool() ? 1 : 0;
		else if (v.isDouble()) cfg.followMouse = v.toInt();
	}
	if (o.contains("hyprConfig")) cfg.hyprConfigPath = o.value("hyprConfig").toString();
	auto rules = [&](const char* key, bool fl) {
		for (const auto& v: o.value(QLatin1String(key)).toArray()) {
			if (v.isString()) addRule(cfg, v.toString(), {}, fl, "tiling.json");
			else {
				auto r = v.toObject();
				addRule(cfg, r.value("class").toString(), r.value("title").toString(), fl, "tiling.json");
			}
		}
	};
	rules("float", true);
	rules("tile", false);
	auto ws = o.value("workspaces").toObject();
	for (auto it = ws.begin(); it != ws.end(); ++it) {
		auto l = it.value().toObject().value("layout").toString().toLower();
		bool ok = false;
		auto id = it.key().toInt(&ok);
		if (ok && (l == "dwindle" || l == "master")) cfg.workspaceLayout.insert(id, l);
	}
	auto binds = o.value("binds").toObject();
	for (auto it = binds.begin(); it != binds.end(); ++it) {
		QStringList chords;
		if (it.value().isString()) chords << it.value().toString();
		else
			for (const auto& c: it.value().toArray()) chords << c.toString();
		chords.removeAll(QString());
		if (chords.isEmpty()) cfg.disabledBinds << it.key();
		else cfg.binds.insert(it.key(), chords);
	}
}

// ---- scheme -------------------------------------------------------------------------------
namespace {
QString normKey(QString k) { return k.remove('_').toLower(); }
} // namespace

QHash<QString, QColor> readSchemeColours(const QString& home, QStringList* filesOut) {
	QHash<QString, QColor> out;
	auto read = [](const QString& path) {
		QFile f(path);
		if (!f.open(QFile::ReadOnly)) return QJsonObject();
		return QJsonDocument::fromJson(f.readAll()).object();
	};
	auto caelestia = home + "/.local/state/caelestia/scheme.json";
	auto cs = read(caelestia).value("colours").toObject();
	if (!cs.isEmpty()) {
		for (auto it = cs.begin(); it != cs.end(); ++it) {
			auto hex = it.value().toString();
			if (!hex.startsWith('#')) hex.prepend('#');
			QColor c(hex);
			if (c.isValid()) out.insert(normKey(it.key()), c);
		}
		if (filesOut) *filesOut << caelestia;
		return out;
	}
	auto matugen = home + "/.local/state/quickshell/user/generated/colors.json";
	auto mc = read(matugen);
	for (auto it = mc.begin(); it != mc.end(); ++it) {
		QColor c(it.value().toString());
		if (c.isValid()) out.insert(normKey(it.key()), c);
	}
	if (!out.isEmpty() && filesOut) *filesOut << matugen;
	return out;
}

QColor resolveColour(const ColourSpec& spec, const QHash<QString, QColor>& scheme, const QColor& under) {
	QColor c;
	int alpha = 255;
	if (!spec.schemeKey.isEmpty()) {
		auto k = normKey(spec.schemeKey);
		c = scheme.value(k);
		if (!c.isValid()) {
			static const QHash<QString, QColor> fallback {
			    {"primary", QColor("#c2c1ff")}, {"outline", QColor("#918f9a")}, {"outlinevariant", QColor("#47464f")},
			    {"onsurfacevariant", QColor("#c8c5d1")}, {"secondary", QColor("#c6c4dd")}, {"tertiary", QColor("#f0b7e1")},
			};
			c = fallback.value(k, QColor("#918f9a"));
		}
		alpha = spec.alpha;
	} else if (spec.literal.isValid()) {
		c = spec.literal;
		alpha = spec.literal.alpha();
	} else {
		return {};
	}
	if (alpha < kNoneAlpha) return {};
	auto base = under.isValid() ? under : QColor("#1c1b1f");
	double a = alpha / 255.0;
	auto mix = [a](int fg, int bg) { return static_cast<int>(std::lround(fg * a + bg * (1 - a))); };
	return QColor::fromRgb(mix(c.red(), base.red()), mix(c.green(), base.green()), mix(c.blue(), base.blue()));
}

} // namespace qmlhost::wm
