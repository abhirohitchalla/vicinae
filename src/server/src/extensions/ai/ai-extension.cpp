#include "ai-extension.hpp"
#include <QBuffer>
#include <QClipboard>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QMimeDatabase>
#include <QRegularExpression>
#include <algorithm>
#include <string_view>
#include "internal/http-client.hpp"
#include "services/ai/document-text-extractor.hpp"
namespace {

constexpr qsizetype MAX_IMAGE_BYTES = 8 * 1024 * 1024;
constexpr std::string_view NO_QUESTION = "NO_QUESTION";
constexpr qsizetype MAX_DOCUMENT_BYTES = 15 * 1024 * 1024;
constexpr std::size_t MAX_DOCUMENTS_SIZE = 1'500'000;
constexpr std::size_t MAX_INLINE_DOCUMENTS_SIZE = 14 * 1024 * 1024;
constexpr std::size_t CHARS_PER_TOKEN = 4;

constexpr auto PLAIN_TEXT_EXTENSIONS = std::to_array<std::string_view>(
    {"txt", "md",  "markdown", "csv", "tsv", "json", "yaml", "yml",   "xml", "log", "tex",
     "py",  "js",  "ts",       "tsx", "jsx", "java", "kt",   "swift", "c",   "cc",  "cpp",
     "h",   "hpp", "cs",       "go",  "rs",  "rb",   "php",  "sql",   "sh"});

constexpr std::string_view AUTO_MEETING_PROMPT =
    "The attached audio is the latest part of a live meeting or call I am in. If someone in it asks a "
    "question (including interview questions), reply in exactly this format:\n"
    "Q: <the question, in one short line>\n\n"
    "<a clear, concise answer I can say out loud>\n\n"
    "Use earlier messages and any reference documents in this conversation as context. If nothing in the "
    "audio "
    "is a question that needs an answer, reply with exactly NO_QUESTION and nothing else.";

constexpr std::string_view MANUAL_MEETING_PROMPT =
    "The attached audio is the latest part of a live meeting or call I am in. Find the most recent question "
    "asked and reply in exactly this format:\n"
    "Q: <the question, in one short line>\n\n"
    "<a clear, concise answer I can say out loud>\n\n"
    "If there is no explicit question, use 'Q: (no question)' and instead give a one-line summary of what "
    "was said and a suggested reply. Use earlier messages and any reference documents in this conversation "
    "as context.";

bool isSupportedGeminiModel(const QString &model) {
  static const auto MODELS = std::to_array<QString>({
      "gemini-3.8-flash",
      "gemini-3.7-flash",
      "gemini-3.6-flash",
      "gemini-3.5-flash",
      "gemini-3.5-flash-lite",
      "gemini-3.1-pro-preview",
      "gemini-3.1-flash-lite",
      "gemini-2.5-pro",
      "gemini-2.5-flash",
      "gemini-2.5-flash-lite",
  });
  return std::ranges::contains(MODELS, model);
}

QString makeDataUrl(const QByteArray &data, const QString &mimeType) {
  return QString("data:%1;base64,%2").arg(mimeType, QString::fromLatin1(data.toBase64()));
}

} // namespace

AiChatView::AiChatView() : m_capture(new MeetingAudioCapture(this)) {
  connect(m_capture, &MeetingAudioCapture::runningChanged, this, &AiChatView::listeningChanged);
  connect(m_capture, &MeetingAudioCapture::failed, this, [this](const QString &message) {
    setError(tr("Could not listen to system audio: %1\nAllow Vicinae in System Settings > Privacy & "
                "Security > Screen & System Audio Recording, then try again.")
                 .arg(message));
  });
  connect(AiService::instance(), &AiService::documentsChanged, this, &AiChatView::documentsChanged);
  connect(m_capture, &MeetingAudioCapture::utteranceEnded, this, [this]() { answerFromMeeting(false); });
  connect(AiService::instance(), &AiService::imageInputEnabledChanged, this,
          &AiChatView::imageInputEnabledChanged);
  connect(AiService::instance(), &AiService::modelChanged, this, &AiChatView::currentModelChanged);
}

bool AiChatView::imageInputEnabled() const { return AiService::instance()->imageInputEnabled(); }

QString AiChatView::currentModel() const { return AiService::instance()->model(); }

void AiChatView::setGeminiModel(const QString &model) {
  if (!imageInputEnabled() || !isSupportedGeminiModel(model)) return;

  AiService::instance()->setModel(model);
  ServiceRegistry::instance()->config()->mergeProviderWithUser(
      "ai", {.preferences = glz::generic::object_t{{"geminiModel", model.toStdString()}}});
}

bool AiChatView::listeningSupported() const {
  return MeetingAudioCapture::isSupported() && AiService::instance()->geminiMode();
}

void AiChatView::setLoading(bool value) {
  if (m_loading == value) return;
  m_loading = value;
  emit loadingChanged();
}

void AiChatView::setError(const QString &error) {
  m_error = error;
  emit errorChanged();
}

QVariantList AiChatView::documents() const {
  QVariantList list;
  for (const auto &document : AiService::instance()->documents()) {
    list.push_back(QVariantMap{{"name", document.name}, {"isFile", document.inlineDataUrl.has_value()}});
  }
  return list;
}

int AiChatView::documentTokens() const {
  std::size_t tokens = 0;
  for (const auto &document : AiService::instance()->documents()) {
    tokens += document.estimatedTokens;
  }
  return static_cast<int>(tokens);
}

void AiChatView::addDocuments(const QList<QUrl> &urls) {
  setError({});
  for (const auto &url : urls) {
    if (!addDocument(url)) break;
  }
}

bool AiChatView::addDocument(const QUrl &url) {
  if (!url.isLocalFile()) return false;

  auto *service = AiService::instance();
  const auto path = url.toLocalFile();
  const QFileInfo info(path);
  const auto name = info.fileName();
  const auto extension = info.suffix().toLower().toStdString();

  if (std::ranges::any_of(service->documents(), [&name](const auto &doc) { return doc.name == name; })) {
    return true;
  }
  if (info.size() > MAX_DOCUMENT_BYTES) {
    setError(tr("%1 is too large. Documents must be 15 MB or smaller.").arg(name));
    return false;
  }

  std::optional<std::string> text;
  if (std::ranges::contains(PLAIN_TEXT_EXTENSIONS, extension)) {
    QFile file(path);
    if (file.open(QIODevice::ReadOnly)) text = file.readAll().toStdString();
  } else {
    text = ai::extractDocumentText(path);
  }

  AiService::ContextDocument document{.name = name};

  if (text && !text->empty()) {
    if (service->documentsTextSize() + text->size() > MAX_DOCUMENTS_SIZE) {
      setError(
          tr("%1 does not fit: documents are limited to about 1.5 million characters in total.").arg(name));
      return false;
    }
    document.estimatedTokens = text->size() / CHARS_PER_TOKEN;
    document.text = std::move(*text);
  } else if (extension == "pdf" && service->geminiMode()) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
      setError(tr("Could not open %1.").arg(name));
      return false;
    }
    auto dataUrl = makeDataUrl(file.readAll(), "application/pdf");
    if (service->documentsInlineSize() + static_cast<std::size_t>(dataUrl.size()) >
        MAX_INLINE_DOCUMENTS_SIZE) {
      setError(tr("%1 does not fit: scanned PDFs are limited to about 10 MB in total.").arg(name));
      return false;
    }
    document.inlineDataUrl = std::move(dataUrl);
  } else {
    setError(tr("Could not read any text from %1. Supported: PDF, Word, RTF, OpenDocument and text files.")
                 .arg(name));
    return false;
  }

  service->addDocument(std::move(document));
  return true;
}

void AiChatView::removeDocument(int index) {
  if (index >= 0) AiService::instance()->removeDocument(static_cast<std::size_t>(index));
}

void AiChatView::toggleListening() {
  if (m_capture->running()) {
    m_capture->stop();
    m_meetingAnswerQueued = false;
    return;
  }
  if (!listeningSupported()) {
    setError(tr("Listening to meetings requires a Gemini API key."));
    return;
  }
  setError({});
  m_capture->start();
}

void AiChatView::answerFromMeeting(bool manual) {
  if (!m_capture->running()) return;
  if (m_loading) {
    m_meetingAnswerQueued = true;
    return;
  }

  const auto wav = m_capture->takePendingWav();
  if (wav.isEmpty()) {
    if (manual) setError(tr("No speech has been heard since the last answer."));
    return;
  }

  const auto prompt = manual ? MANUAL_MEETING_PROMPT : AUTO_MEETING_PROMPT;
  auto request = m_history;
  request.push_back({.role = "user",
                     .content = std::string(prompt),
                     .imageDataUrls = {},
                     .audioDataUrls = {makeDataUrl(wav, "audio/wav")}});

  setError({});
  setLoading(true);

  auto *watcher = new QFutureWatcher<std::expected<QString, std::string>>(this);
  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, manual]() {
    watcher->deleteLater();
    setLoading(false);

    const auto result = watcher->result();
    if (!result) {
      setError(QString::fromStdString(result.error()));
    } else if (const auto reply = result->trimmed(); !reply.startsWith(QString::fromUtf8(NO_QUESTION))) {
      m_history.push_back({.role = "user", .content = "[Meeting audio excerpt]"});
      m_history.push_back({.role = "assistant", .content = reply.toStdString()});
      appendMessage("assistant", reply);
    } else if (manual) {
      setError(tr("No question was detected in the latest audio."));
    }

    if (m_meetingAnswerQueued) {
      m_meetingAnswerQueued = false;
      answerFromMeeting(false);
    }
  });
  watcher->setFuture(AiService::instance()->ask(request));
}

void AiChatView::appendMessage(const QString &role, const QString &content) {
  QVariantMap m;
  m["role"] = role;
  m["content"] = content;
  m_messages.push_back(m);
  emit messagesChanged();
}

void AiChatView::sendMessage(const QString &text) {
  if ((text.trimmed().isEmpty() && m_attachedImages.empty()) || m_loading) return;

  const auto promptText = text.trimmed();
  const auto prompt = promptText.isEmpty() ? tr("Describe these images.") : promptText;

  std::vector<QString> imageDataUrls;
  QStringList imageNames;
  for (const auto &attachment : m_attachedImages) {
    imageDataUrls.push_back(attachment.dataUrl);
    imageNames.push_back(attachment.name);
  }
  clearAllAttachedImages();

  QString userPrompt = prompt;
  if (!imageNames.isEmpty()) { userPrompt = tr("%1\n[Images: %2]").arg(prompt, imageNames.join(", ")); }
  appendMessage("user", userPrompt);

  m_history.push_back({"user", prompt.toStdString(), imageDataUrls});

  m_error.clear();
  emit errorChanged();
  m_loading = true;
  emit loadingChanged();

  auto *watcher = new QFutureWatcher<std::expected<QString, std::string>>(this);

  connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher]() {
    watcher->deleteLater();
    m_loading = false;
    emit loadingChanged();

    const auto result = watcher->result();

    if (!result) {
      m_error = QString::fromStdString(result.error());
      emit errorChanged();
      return;
    }

    m_history.push_back({"assistant", result->toStdString()});
    appendMessage("assistant", *result);

    for (auto &entry : m_history)
      entry.imageDataUrls.clear();
  });

  watcher->setFuture(AiService::instance()->ask(m_history));
}

void AiChatView::attachImage(const QUrl &url) {
  if (!imageInputEnabled() || !url.isLocalFile()) return;

  QFile file(url.toLocalFile());
  if (!file.open(QIODevice::ReadOnly)) {
    m_error = tr("Could not open the selected image.");
    emit errorChanged();
    return;
  }
  if (file.size() > MAX_IMAGE_BYTES) {
    m_error = tr("Images must be 8 MB or smaller.");
    emit errorChanged();
    return;
  }

  QMimeDatabase mimeDatabase;
  const auto mimeType = mimeDatabase.mimeTypeForFile(file.fileName(), QMimeDatabase::MatchContent).name();
  if (!mimeType.startsWith("image/")) {
    m_error = tr("Choose an image file.");
    emit errorChanged();
    return;
  }

  const auto data = file.readAll();
  if (data.isEmpty()) {
    m_error = tr("The selected image is empty.");
    emit errorChanged();
    return;
  }

  m_attachedImages.push_back(
      AttachedImage{QFileInfo(file.fileName()).fileName(), url, makeDataUrl(data, mimeType)});
  m_error.clear();
  emit errorChanged();
  emit attachedImagesChanged();
}

bool AiChatView::pasteImage() {
  if (!imageInputEnabled()) return false;

  const auto *mimeData = QGuiApplication::clipboard()->mimeData();
  if (!mimeData) return false;

  if (mimeData->hasFormat("image/png")) {
    QByteArray data = mimeData->data("image/png");
    if (!data.isEmpty()) {
      if (data.size() > MAX_IMAGE_BYTES) {
        m_error = tr("The pasted image must be 8 MB or smaller.");
        emit errorChanged();
        return true;
      }
      m_attachedImages.push_back(AttachedImage{tr("Pasted image"), QUrl(makeDataUrl(data, "image/png")),
                                               makeDataUrl(data, "image/png")});
      m_error.clear();
      emit errorChanged();
      emit attachedImagesChanged();
      return true;
    }
  }

  if (mimeData->hasImage()) {
    const auto image = qvariant_cast<QImage>(mimeData->imageData());
    if (!image.isNull()) {
      QByteArray data;
      QBuffer buffer(&data);
      buffer.open(QIODevice::WriteOnly);
      if (!image.save(&buffer, "PNG") || data.size() > MAX_IMAGE_BYTES) {
        m_error = tr("The pasted image must be 8 MB or smaller.");
        emit errorChanged();
        return true;
      }

      m_attachedImages.push_back(AttachedImage{tr("Pasted image"), QUrl(makeDataUrl(data, "image/png")),
                                               makeDataUrl(data, "image/png")});
      m_error.clear();
      emit errorChanged();
      emit attachedImagesChanged();
      return true;
    }
  }

  if (mimeData->hasUrls()) {
    const auto urls = mimeData->urls();
    if (!urls.isEmpty() && urls.first().isLocalFile()) {
      QMimeDatabase mimeDatabase;
      const auto mimeType =
          mimeDatabase.mimeTypeForFile(urls.first().toLocalFile(), QMimeDatabase::MatchExtension).name();
      if (mimeType.startsWith("image/")) {
        attachImage(urls.first());
        return true;
      }
    }
  }

  if (mimeData->hasHtml()) {
    QString html = mimeData->html();
    QRegularExpression re("<img[^>]+src=[\"']([^\"']+)[\"']", QRegularExpression::CaseInsensitiveOption);
    auto match = re.match(html);
    if (match.hasMatch()) {
      QString src = match.captured(1);
      if (src.startsWith("data:image/")) {
        m_attachedImages.push_back(AttachedImage{tr("Pasted image"), QUrl(src), src});
        m_error.clear();
        emit errorChanged();
        emit attachedImagesChanged();
        return true;
      } else if (src.startsWith("http://") || src.startsWith("https://")) {
        m_loading = true;
        emit loadingChanged();

        http::Client client;
        auto *watcher = new QFutureWatcher<http::Client::Result<QByteArray>>(this);
        connect(watcher, &QFutureWatcherBase::finished, this, [this, watcher, src]() {
          watcher->deleteLater();
          m_loading = false;
          emit loadingChanged();

          auto res = watcher->result();
          if (!res) {
            m_error = tr("Failed to download image: %1").arg(QString::fromStdString(res.error()));
            emit errorChanged();
            return;
          }

          QImage image;
          if (!image.loadFromData(res.value())) {
            m_error = tr("Invalid image format from URL.");
            emit errorChanged();
            return;
          }

          QByteArray data;
          QBuffer buffer(&data);
          buffer.open(QIODevice::WriteOnly);
          if (!image.save(&buffer, "PNG") || data.size() > MAX_IMAGE_BYTES) {
            m_error = tr("The pasted image must be 8 MB or smaller.");
            emit errorChanged();
            return;
          }

          m_attachedImages.push_back(AttachedImage{tr("Pasted image (URL)"),
                                                   QUrl(makeDataUrl(data, "image/png")),
                                                   makeDataUrl(data, "image/png")});
          m_error.clear();
          emit errorChanged();
          emit attachedImagesChanged();
        });

        watcher->setFuture(client.getRaw(src));
        return true;
      } else if (src.startsWith("file://")) {
        attachImage(QUrl(src));
        return true;
      }
    }
  }

  if (mimeData->hasText()) {
    QString text = mimeData->text().trimmed();
    // The Raycast script seems to provide shell-escaped file paths
    text.replace("\\ ", " ");

    if (text.startsWith("file://")) { text = QUrl(text).toLocalFile(); }

    if (!text.isEmpty() && text.startsWith("/") && QFile::exists(text)) {
      QMimeDatabase mimeDatabase;
      const auto mimeType = mimeDatabase.mimeTypeForFile(text, QMimeDatabase::MatchExtension).name();
      if (mimeType.startsWith("image/")) {
        attachImage(QUrl::fromLocalFile(text));
        return true;
      }
    }
  }

  return false;
}

void AiChatView::copyToClipboard(const QString &text) {
  if (!text.isEmpty()) { QGuiApplication::clipboard()->setText(text); }
}

bool AiChatView::inputFilter(QKeyEvent *event) {
  if (!event->matches(QKeySequence::Paste)) return false;
  return pasteImage();
}

QVariantList AiChatView::attachedImages() const {
  QVariantList list;
  for (const auto &img : m_attachedImages) {
    QVariantMap map;
    map["name"] = img.name;
    map["preview"] = img.preview;
    list.push_back(map);
  }
  return list;
}

void AiChatView::clearAttachedImage(int index) {
  if (index >= 0 && static_cast<std::size_t>(index) < m_attachedImages.size()) {
    m_attachedImages.erase(m_attachedImages.begin() + index);
    emit attachedImagesChanged();
  }
}

void AiChatView::clearAllAttachedImages() {
  if (!m_attachedImages.empty()) {
    m_attachedImages.clear();
    emit attachedImagesChanged();
  }
}

void AiChatView::clearChat() {
  m_messages.clear();
  m_history.clear();
  emit messagesChanged();
}
