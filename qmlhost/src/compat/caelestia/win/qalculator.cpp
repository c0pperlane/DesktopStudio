// Windows Qalculator: same QML API as upstream (eval, evalAsync, result, rawResult, busy), but
// without libqalculate (no MSVC build). A small built-in evaluator handles arithmetic:
// + - * / % ^ (and **), parentheses, implicit multiplication ("2pi"), unary +/-, percent
// literals ("15%"), constants pi/e/tau, and sqrt cbrt abs exp ln log log2 log10 sin cos tan
// asin acos atan sinh cosh tanh floor ceil round min max pow. Units and currency are not
// supported (upstream follow-up: build libqalculate with MSYS2/clang-cl).
#include "qalculator.hpp"

#include <qlocale.h>
#include <qstringlist.h>
#include <qtconcurrentrun.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

#include "util/i18n.hpp"

namespace qmlhost::commands {
using CalculatorFn = QPair<QString, QString> (*)(const QString& expr);
void setCalculator(CalculatorFn fn); // src/commands (`qalc`)
} // namespace qmlhost::commands

namespace caelestia::shell {

using Qt::StringLiterals::operator""_s;
using util::i18n::mark;

namespace {

class Parser {
public:
	explicit Parser(QString s): src(std::move(s)) {}

	double parse() {
		auto v = expr();
		skip();
		if (pos < src.size()) throw std::runtime_error("unexpected '" + QString(src[pos]).toStdString() + "'");
		return v;
	}

private:
	QString src;
	qsizetype pos = 0;

	void skip() {
		while (pos < src.size() && src[pos].isSpace()) pos++;
	}
	bool eat(QStringView tok) {
		skip();
		if (src.mid(pos, tok.size()) == tok) {
			pos += tok.size();
			return true;
		}
		return false;
	}
	double expr() {
		auto v = term();
		for (;;) {
			if (eat(u"+")) v += term();
			else if (eat(u"-")) v -= term();
			else return v;
		}
	}
	double term() {
		auto v = unary();
		for (;;) {
			skip();
			if (src.mid(pos, 2) == u"**") return v; // handled in power()
			if (eat(u"*") || eat(u"×")) v *= unary();
			else if (eat(u"/") || eat(u"÷")) {
				auto d = unary();
				if (d == 0) throw std::runtime_error("division by zero");
				v /= d;
			} else if (eat(u"mod")) v = std::fmod(v, unary());
			else if (pos < src.size() && (src[pos].isLetter() || src[pos] == u'(')) v *= unary(); // implicit
			else return v;
		}
	}
	double unary() {
		if (eat(u"-")) return -unary();
		if (eat(u"+")) return unary();
		return power();
	}
	double power() {
		auto base = postfix();
		if (eat(u"^") || eat(u"**")) return std::pow(base, unary());
		return base;
	}
	double postfix() {
		auto v = primary();
		for (;;) {
			skip();
			if (pos < src.size() && src[pos] == u'%' && !(pos + 1 < src.size() && (src[pos + 1].isDigit() || src[pos + 1] == u'('))) {
				pos++;
				v /= 100.0;
			} else if (pos < src.size() && src[pos] == u'!') {
				pos++;
				v = std::tgamma(v + 1.0);
			} else if (pos < src.size() && src[pos] == u'%') {
				pos++;
				v = std::fmod(v, primary());
			} else return v;
		}
	}
	double primary() {
		skip();
		if (eat(u"(")) {
			auto v = expr();
			if (!eat(u")")) throw std::runtime_error("missing ')'");
			return v;
		}
		if (pos < src.size() && (src[pos].isDigit() || src[pos] == u'.')) {
			auto start = pos;
			while (pos < src.size() && (src[pos].isDigit() || src[pos] == u'.' || src[pos] == u'_')) pos++;
			if (pos < src.size() && (src[pos] == u'e' || src[pos] == u'E') && pos + 1 < src.size() &&
			    (src[pos + 1].isDigit() || src[pos + 1] == u'-' || src[pos + 1] == u'+')) {
				pos += 2;
				while (pos < src.size() && src[pos].isDigit()) pos++;
			}
			bool ok = false;
			auto v = src.mid(start, pos - start).remove(u'_').toDouble(&ok);
			if (!ok) throw std::runtime_error("bad number");
			return v;
		}
		if (pos < src.size() && (src[pos].isLetter() || src[pos] == u'π')) {
			auto start = pos;
			while (pos < src.size() && (src[pos].isLetterOrNumber() || src[pos] == u'π')) pos++;
			auto name = src.mid(start, pos - start).toLower();
			if (name == u"pi"_s || name == u"π"_s) return std::numbers::pi;
			if (name == u"e"_s) return std::numbers::e;
			if (name == u"tau"_s) return 2 * std::numbers::pi;
			if (name == u"inf"_s || name == u"infinity"_s) return INFINITY;
			if (!eat(u"(")) throw std::runtime_error("unknown variable \"" + name.toStdString() + "\"");
			QList<double> args {expr()};
			while (eat(u",") || eat(u";")) args.append(expr());
			if (!eat(u")")) throw std::runtime_error("missing ')'");
			return call(name, args);
		}
		throw std::runtime_error(pos < src.size() ? "unexpected '" + QString(src[pos]).toStdString() + "'" : "unexpected end of expression");
	}
	static double call(const QString& f, const QList<double>& a) {
		auto one = [&](double (*fn)(double)) {
			if (a.size() != 1) throw std::runtime_error(f.toStdString() + "() takes one argument");
			return fn(a[0]);
		};
		if (f == u"sqrt"_s) return one(std::sqrt);
		if (f == u"cbrt"_s) return one(std::cbrt);
		if (f == u"abs"_s) return one(std::fabs);
		if (f == u"exp"_s) return one(std::exp);
		if (f == u"ln"_s) return one(std::log);
		if (f == u"log"_s || f == u"log10"_s) return a.size() == 2 ? std::log(a[0]) / std::log(a[1]) : one(std::log10);
		if (f == u"log2"_s) return one(std::log2);
		if (f == u"sin"_s) return one(std::sin);
		if (f == u"cos"_s) return one(std::cos);
		if (f == u"tan"_s) return one(std::tan);
		if (f == u"asin"_s || f == u"arcsin"_s) return one(std::asin);
		if (f == u"acos"_s || f == u"arccos"_s) return one(std::acos);
		if (f == u"atan"_s || f == u"arctan"_s) return one(std::atan);
		if (f == u"sinh"_s) return one(std::sinh);
		if (f == u"cosh"_s) return one(std::cosh);
		if (f == u"tanh"_s) return one(std::tanh);
		if (f == u"floor"_s) return one(std::floor);
		if (f == u"ceil"_s) return one(std::ceil);
		if (f == u"round"_s) return one(std::round);
		if ((f == u"pow"_s) && a.size() == 2) return std::pow(a[0], a[1]);
		if (f == u"min"_s) return *std::min_element(a.begin(), a.end());
		if (f == u"max"_s) return *std::max_element(a.begin(), a.end());
		throw std::runtime_error("unknown function \"" + f.toStdString() + "\"");
	}
};

QString formatNumber(double v) {
	if (std::isnan(v)) return u"undefined"_s;
	if (std::isinf(v)) return v > 0 ? u"∞"_s : u"-∞"_s;
	if (std::abs(v) < 1e-12) v = 0;
	auto s = QString::number(v, 'g', 12);
	if (s.contains(u'e')) return s;
	return s;
}

} // namespace

QMutex Qalculator::s_calculatorMutex;

namespace {
// `qalc` (the launcher's calculator fallback) uses the same evaluator.
QPair<QString, QString> qalcEvaluate(const QString& expr) {
	Qalculator q;
	return {q.eval(expr, true), q.eval(expr, false)};
}
const bool k_registerQalc = (qmlhost::commands::setCalculator(&qalcEvaluate), true);
} // namespace

Qalculator::Qalculator(QObject* parent)
    : QObject(parent) {}

QString Qalculator::eval(const QString& expr, bool printExpr) {
	if (expr.isEmpty()) return {};
	const auto [formatted, raw] = evaluate(expr);
	return printExpr ? formatted : raw;
}

void Qalculator::evalAsync(const QString& expr) {
	const auto gen = ++m_generation;
	if (expr.isEmpty()) {
		clearResult();
		setBusy(false);
		return;
	}
	setBusy(true);
	QtConcurrent::run([expr] { return evaluate(expr); }).then(this, [this, gen](const QPair<QString, QString>& result) {
		applyResult(gen, result);
	});
}

QString Qalculator::result() const { return m_result; }
QString Qalculator::rawResult() const { return m_rawResult; }
bool Qalculator::busy() const { return m_busy; }

QPair<QString, QString> Qalculator::evaluate(const QString& expr) {
	try {
		Parser p(expr.trimmed());
		const auto raw = formatNumber(p.parse());
		return {u"%1 = %2"_s.arg(expr.trimmed(), raw), raw};
	} catch (const std::exception& e) {
		const auto msg = QString::fromStdString(e.what());
		// TRANSLATORS: %1 = a message from the calculator, we don't translate it
		return {mark(u"error: %1"_s, {msg}), msg};
	}
}

void Qalculator::applyResult(quint64 gen, const QPair<QString, QString>& result) {
	if (gen != m_generation) return;
	const auto& [formatted, raw] = result;
	if (m_result != formatted) {
		m_result = formatted;
		emit resultChanged();
	}
	if (m_rawResult != raw) {
		m_rawResult = raw;
		emit rawResultChanged();
	}
	setBusy(false);
}

void Qalculator::clearResult() {
	if (!m_result.isEmpty()) {
		m_result.clear();
		emit resultChanged();
	}
	if (!m_rawResult.isEmpty()) {
		m_rawResult.clear();
		emit rawResultChanged();
	}
}

void Qalculator::setBusy(bool busy) {
	if (m_busy == busy) return;
	m_busy = busy;
	emit busyChanged();
}

} // namespace caelestia::shell
