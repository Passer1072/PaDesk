#pragma once
#include <QString>

namespace PaDesk::Startup {
// A nonempty root always selects an isolated location for tests and self-check.
bool enabled(const QString &testRoot);
bool setEnabled(bool on, const QString &testRoot, QString *error);
} // namespace PaDesk::Startup
