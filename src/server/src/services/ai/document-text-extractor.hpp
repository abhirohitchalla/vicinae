#pragma once
#include <QString>
#include <optional>
#include <string>

namespace ai {

/**
 * Extracts the plain text of a document (PDF, Word, RTF, OpenDocument, HTML) using native APIs.
 * Returns std::nullopt when the format is not supported or the document holds no text, e.g. a scanned PDF.
 */
std::optional<std::string> extractDocumentText(const QString &path);

} // namespace ai
