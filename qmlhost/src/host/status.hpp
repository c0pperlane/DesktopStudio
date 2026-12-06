#pragma once
// status.json writer (CONTRACT.md):
// { "version":1, "pid":..., "state":"starting|running|error|stopped", "generation":N,
//   "lastReload":"ISO", "errors":[{file,line,column,message}], "warnings":N }

#include <qdatetime.h>
#include <qlist.h>
#include <qobject.h>
#include <qstring.h>
#include <qtimer.h>

#include "core/dshooks.hpp"

namespace qmlhost {

class StatusWriter: public QObject {
	Q_OBJECT;

public:
	explicit StatusWriter(QString path, QString configDir, QObject* parent = nullptr);
	~StatusWriter() override;

	static void setGpuInfo(const QString& adapter, bool discrete, int fpsCap);
	static void setFpsCap(int fpsCap);

	void setState(const QString& state);
	[[nodiscard]] QString state() const { return this->mState; }

	// A generation finished loading (initial load or reload).
	void generationLoaded();
	// A load failed. `keepsRunning` is true when an older generation keeps running.
	void loadFailed(const QList<qs::ds::LoadError>& errors, bool keepsRunning);

	[[nodiscard]] int generation() const { return this->mGeneration; }
	[[nodiscard]] QList<qs::ds::LoadError> errors() const { return this->mErrors; }

	// Write now (synchronously).
	void writeNow();
	// Coalesced write (warnings counter changes are frequent).
	void scheduleWrite();

	// Converts a hook error to the CONTRACT form (file relative to the config dir).
	[[nodiscard]] qs::ds::LoadError normalize(const qs::ds::LoadError& error) const;

private:
	QString path;
	QString configDir;
	QString mState = "starting";
	int mGeneration = 0;
	QDateTime lastReload;
	QList<qs::ds::LoadError> mErrors;
	QTimer writeTimer;
};

} // namespace qmlhost
