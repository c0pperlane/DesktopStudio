// Shader fix-up for shells that ship their own shaders (see launch.hpp installShaderCache), plus
// drive-letter URL repair ("d:/x.png" -> file:///D:/x.png) in the same QML URL interceptor.
//
// Quickshell configs often ship `foo.frag` + a prebuilt `foo.frag.qsb` built on Linux with
// `qsb --glsl ... ` only, so there is no HLSL and Qt's default D3D11 backend cannot load it.
// At load time every *.frag / *.vert / *.comp under the config is baked in-process (QShaderBaker,
// the library behind `qsb`) with SPIR-V 1.0, GLSL, HLSL 50 and MSL 12 into
// <home>\.cache\qmlhost-qsb\<relative path>.qsb; stale entries are rebaked by mtime.
// A QML URL interceptor then maps a .qsb URL inside the config (including `qs:@/qs/...` and `root:`)
// to the baked file when one exists.
#include <qdir.h>
#include <qdiriterator.h>
#include <qfile.h>
#include <qfileinfo.h>
#include <qhash.h>
#include <qloggingcategory.h>
#include <qmutex.h>
#include <qqmlabstracturlinterceptor.h>
#include <qqmlengine.h>
#include <qurl.h>

#include <rhi/qshader.h>
#include <rhi/qshaderbaker.h>

#include "core/generation.hpp"
#include "core/plugin.hpp"
#include "hostcommon.hpp"
#include "launch.hpp"

namespace qmlhost {

namespace {

Q_LOGGING_CATEGORY(logShaderCache, "qmlhost.shadercache", QtInfoMsg)

struct ShaderCacheState {
	QMutex mutex;
	QString configDir; // forward slashes, no trailing slash
	QHash<QString, QString> redirects; // lowercased config-relative .qsb path -> baked file
};

ShaderCacheState& state() {
	static ShaderCacheState s;
	return s;
}

QShader tryBakeTargets(
    const QString& source,
    QShader::Stage stage,
    const QList<QShaderBaker::GeneratedShader>& targets,
    QString* errOut
) {
	QShaderBaker baker;
	baker.setSourceFileName(source, stage);
	baker.setGeneratedShaders(targets);
	if (stage == QShader::VertexStage) {
		baker.setGeneratedShaderVariants({QShader::StandardShader, QShader::BatchableVertexShader});
	} else {
		baker.setGeneratedShaderVariants({QShader::StandardShader});
	}
	auto shader = baker.bake();
	if (!shader.isValid() && errOut) *errOut = baker.errorMessage();
	return shader;
}

bool bake(const QString& source, const QString& out) {
	QShader::Stage stage = QShader::FragmentStage;
	if (source.endsWith(".vert", Qt::CaseInsensitive)) stage = QShader::VertexStage;
	else if (source.endsWith(".comp", Qt::CaseInsensitive)) stage = QShader::ComputeStage;

	QString err;
	// Try full legacy + modern target set first; if `#version 440` integer/texelFetch features fail on
	// GLSL 100es/120, fall back to modern desktop/HLSL targets so D3D11/Vulkan/GL 3.3+ succeed cleanly.
	auto shader = tryBakeTargets(
	    source,
	    stage,
	    {
	        {QShader::SpirvShader, QShaderVersion(100)},
	        {QShader::GlslShader, QShaderVersion(100, QShaderVersion::GlslEs)},
	        {QShader::GlslShader, QShaderVersion(300, QShaderVersion::GlslEs)},
	        {QShader::GlslShader, QShaderVersion(120)},
	        {QShader::GlslShader, QShaderVersion(150)},
	        {QShader::GlslShader, QShaderVersion(330)},
	        {QShader::HlslShader, QShaderVersion(50)},
	        {QShader::MslShader, QShaderVersion(12)},
	    },
	    &err
	);
	if (!shader.isValid()) {
		shader = tryBakeTargets(
		    source,
		    stage,
		    {
		        {QShader::SpirvShader, QShaderVersion(100)},
		        {QShader::GlslShader, QShaderVersion(300, QShaderVersion::GlslEs)},
		        {QShader::GlslShader, QShaderVersion(330)},
		        {QShader::GlslShader, QShaderVersion(440)},
		        {QShader::HlslShader, QShaderVersion(50)},
		        {QShader::MslShader, QShaderVersion(12)},
		    },
		    &err
		);
	}
	if (!shader.isValid()) {
		shader = tryBakeTargets(
		    source,
		    stage,
		    {
		        {QShader::SpirvShader, QShaderVersion(100)},
		        {QShader::GlslShader, QShaderVersion(440)},
		        {QShader::HlslShader, QShaderVersion(50)},
		    },
		    &err
		);
	}
	if (!shader.isValid()) {
		qCWarning(logShaderCache).noquote() << "could not bake" << QDir::toNativeSeparators(source) << ":" << err;
		return false;
	}
	QDir().mkpath(QFileInfo(out).absolutePath());
	QFile f(out);
	if (!f.open(QFile::WriteOnly | QFile::Truncate)) return false;
	f.write(shader.serialized());
	return true;
}

class ShaderUrlInterceptor: public QQmlAbstractUrlInterceptor {
public:
	QUrl intercept(const QUrl& url, DataType type) override {
		Q_UNUSED(type);
		// Linux configs build URLs from paths ("/home/x/a.png" is a relative URL that resolves to
		// file:). Windows paths from Quickshell.shellPath()/env ("D:/x/a.png") parse with scheme "d",
		// so a one-letter scheme is taken as a drive letter.
		if (url.scheme().size() == 1 && url.scheme()[0].isLetter()) {
			auto fixed = QUrl::fromLocalFile(url.scheme().toUpper() + ":" + url.path());
			return this->intercept(fixed, type);
		}
		const auto scheme = url.scheme();
		if (!url.isLocalFile() && scheme != "qs" && scheme != "root") return url;
		auto path = url.path();
		if (!path.endsWith(".qsb", Qt::CaseInsensitive)) return url;
		auto& s = state();
		QMutexLocker lock(&s.mutex);
		if (s.redirects.isEmpty()) return url;

		QString local;
		if (url.isLocalFile()) {
			local = QDir::fromNativeSeparators(url.toLocalFile());
		} else if (scheme == "root") {
			if (path.startsWith('/')) path = path.sliced(1);
			local = s.configDir + "/" + path;
		} else if (scheme == "qs" && path.startsWith("@/qs/")) {
			local = s.configDir + "/" + path.sliced(5);
		} else {
			local = path;
		}
		if (local.startsWith("//")) local = local.mid(1);
		if (local.size() > 2 && local[0] == '/' && local[2] == ':') local = local.mid(1); // "/C:/..."
		local = QDir::cleanPath(local);
		if (!local.startsWith(s.configDir + "/", Qt::CaseInsensitive)) return url;
		auto rel = local.mid(s.configDir.size() + 1).toLower();
		auto it = s.redirects.constFind(rel);
		if (it == s.redirects.constEnd()) return url;
		return QUrl::fromLocalFile(it.value());
	}
};

class ShaderCachePlugin: public QsEnginePlugin {
	QString name() override { return "qmlhost-shadercache"; }
	void constructGeneration(EngineGeneration& generation) override {
		static ShaderUrlInterceptor interceptor;
		if (generation.engine) generation.engine->addUrlInterceptor(&interceptor);
	}
};

QS_REGISTER_PLUGIN(ShaderCachePlugin);

} // namespace

void installShaderCache(const QString& configDirIn, const QString& homeDir) {
	auto configDir = QDir::fromNativeSeparators(QDir(configDirIn).absolutePath());
	auto cacheRoot = QDir::fromNativeSeparators(homeDir) + "/.cache/qmlhost-qsb";
	QHash<QString, QString> redirects;
	int baked = 0;
	int reused = 0;

	QDirIterator it(configDir, {"*.frag", "*.vert", "*.comp"}, QDir::Files, QDirIterator::Subdirectories);
	while (it.hasNext()) {
		auto src = it.next();
		auto rel = src.mid(configDir.size() + 1);
		if (rel.startsWith(".git/") || rel.startsWith("plugin/") || rel.contains("/node_modules/")) continue;
		auto out = cacheRoot + "/" + rel + ".qsb";
		QFileInfo srcInfo(src);
		QFileInfo outInfo(out);
		if (!outInfo.exists() || outInfo.lastModified() < srcInfo.lastModified()) {
			if (!bake(src, out)) continue;
			baked++;
		} else {
			reused++;
		}
		redirects.insert((rel + ".qsb").toLower(), out);
		// `foo.qsb` next to `foo.frag`
		auto base = rel.left(rel.lastIndexOf('.'));
		if (!redirects.contains((base + ".qsb").toLower())) redirects.insert((base + ".qsb").toLower(), out);
	}

	// Prebuilt .qsb without HLSL and without a source: nothing to rebake from, say so once.
	QDirIterator q(configDir, {"*.qsb"}, QDir::Files, QDirIterator::Subdirectories);
	while (q.hasNext()) {
		auto file = q.next();
		auto rel = file.mid(configDir.size() + 1);
		if (redirects.contains(rel.toLower())) continue;
		QFile f(file);
		if (!f.open(QFile::ReadOnly)) continue;
		auto shader = QShader::fromSerialized(f.readAll());
		if (shader.isValid() && shader.shader({QShader::HlslShader, QShaderVersion(50)}).shader().isEmpty())
			qCWarning(logShaderCache).noquote() << rel << "has no HLSL and no .frag/.vert source next to it; it will not load on D3D11";
	}

	auto& s = state();
	QMutexLocker lock(&s.mutex);
	s.configDir = configDir;
	s.redirects = std::move(redirects);
	if (baked + reused > 0) qCInfo(logShaderCache) << "shaders: baked" << baked << "reused" << reused << "->" << cacheRoot;
}

} // namespace qmlhost
