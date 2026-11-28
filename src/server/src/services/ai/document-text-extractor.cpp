#include "document-text-extractor.hpp"
#include <QtGlobal>

#ifndef Q_OS_MACOS

namespace ai {

std::optional<std::string> extractDocumentText(const QString &) { return std::nullopt; }

} // namespace ai

#endif
