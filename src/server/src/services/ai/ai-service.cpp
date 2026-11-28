#include "ai-service.hpp"
#include <glaze/core/reflect.hpp>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QFutureWatcher>
#include <QPromise>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <functional>
#include <string_view>

namespace {

constexpr int MAX_TRANSIENT_RETRIES = 3;

constexpr std::string_view DOCUMENTS_INTRO =
    "Reference documents for this conversation follow. When a question relates to them, base your answer on "
    "their content and say which document it comes from. If they do not cover the question, answer from "
    "general knowledge.";
constexpr std::string_view DOCUMENTS_ACK = "Understood. I will use these documents when answering.";

QString documentHeader(const AiService::ContextDocument &document) {
  return QString("=== Document: %1 ===").arg(document.name);
}

bool isTransientServiceError(const std::string &error) {
  return error.contains("429") || error.contains("503") || error.contains("RESOURCE_EXHAUSTED") ||
         error.contains("UNAVAILABLE");
}

} // namespace

AiService::AiService() {
  m_client.setBaseUrl(m_baseUrl);
  m_client.setUserAgent("vicinae-ai/1.0");
}

AiService *AiService::instance() {
  static auto *svc = new AiService();
  return svc;
}

void AiService::setBaseUrl(const QString &url) {
  if (url.isEmpty()) return;
  m_baseUrl = url;
  while (m_baseUrl.endsWith('/')) {
    m_baseUrl.chop(1);
  }
  m_client.setBaseUrl(m_baseUrl);
}

void AiService::setModel(const QString &model) {
  if (model.isEmpty() || m_model == model) return;
  m_model = model;
  emit modelChanged();
}

void AiService::setSystemPrompt(const QString &prompt) { m_systemPrompt = prompt; }

void AiService::setApiKey(const QString &apiKey) {
  m_apiKey = apiKey;
  if (m_geminiMode) {
    m_client.setBearer(QString{});
    m_client.setGoogleApiKey(QString{}); // we now use the URL parameter instead
  } else {
    m_client.setBearer(apiKey);
    m_client.setGoogleApiKey(QString{});
  }
}

void AiService::addDocument(ContextDocument document) {
  m_documents.emplace_back(std::move(document));
  emit documentsChanged();
}

void AiService::removeDocument(std::size_t index) {
  if (index >= m_documents.size()) return;
  m_documents.erase(m_documents.begin() + static_cast<std::ptrdiff_t>(index));
  emit documentsChanged();
}

std::size_t AiService::documentsTextSize() const {
  std::size_t size = 0;
  for (const auto &document : m_documents) {
    size += document.text.size();
  }
  return size;
}

std::size_t AiService::documentsInlineSize() const {
  std::size_t size = 0;
  for (const auto &document : m_documents) {
    if (document.inlineDataUrl) size += static_cast<std::size_t>(document.inlineDataUrl->size());
  }
  return size;
}

void AiService::setTemperature(double temperature) { m_temperature = temperature; }

void AiService::setTemperatureEnabled(bool enabled) { m_temperatureEnabled = enabled; }

void AiService::setImageInputEnabled(bool enabled) {
  if (m_imageInputEnabled == enabled) return;
  m_imageInputEnabled = enabled;
  emit imageInputEnabledChanged();
}

void AiService::setGeminiMode(bool enabled) { m_geminiMode = enabled; }

QFuture<std::expected<QString, std::string>> AiService::ask(const std::vector<ChatMessage> &history) {
  using Result = std::expected<QString, std::string>;

  auto promise = std::make_shared<QPromise<Result>>();
  auto future = promise->future();
  auto attempt = std::make_shared<std::function<void(int)>>();
  const auto requestHistory = history;

  *attempt = [this, promise, attempt, requestHistory](int retryCount) {
    auto *watcher = new QFutureWatcher<Result>(this);
    connect(watcher, &QFutureWatcherBase::finished, this,
            [this, promise, attempt, requestHistory, retryCount, watcher]() {
              const auto result = watcher->result();
              watcher->deleteLater();

              if (!result && isTransientServiceError(result.error()) && retryCount < MAX_TRANSIENT_RETRIES) {
                QTimer::singleShot(std::chrono::seconds(1 << retryCount), this,
                                   [attempt, retryCount]() { (*attempt)(retryCount + 1); });
                return;
              }

              if (!result && isTransientServiceError(result.error())) {
                promise->addResult(std::unexpected(result.error() + "\n" +
                                                   tr("The model remained busy after automatic retries. Try "
                                                      "again shortly or choose another model.")
                                                       .toStdString()));
              } else {
                promise->addResult(result);
              }
              promise->finish();
            });
    watcher->setFuture(askOnce(requestHistory));
  };

  (*attempt)(0);
  return future;
}

QFuture<std::expected<QString, std::string>> AiService::askOnce(const std::vector<ChatMessage> &history) {
  if (m_geminiMode) return askGeminiNative(history);

  QJsonObject request;
  request["model"] = m_model;
  if (m_temperatureEnabled) request["temperature"] = m_temperature;
  request["stream"] = false;

  QJsonArray messages;

  QString systemContent = m_systemPrompt;
  if (!m_documents.empty()) {
    systemContent += "\n\n" + QString::fromUtf8(DOCUMENTS_INTRO);
    for (const auto &document : m_documents) {
      if (document.inlineDataUrl) continue;
      systemContent += "\n\n" + documentHeader(document) + "\n" + QString::fromStdString(document.text);
    }
  }
  if (!systemContent.trimmed().isEmpty()) {
    messages.push_back(QJsonObject{{"role", "system"}, {"content", systemContent.trimmed()}});
  }

  for (const auto &msg : history) {
    QJsonObject message{{"role", QString::fromStdString(msg.role)}};
    if (msg.imageDataUrls.empty()) {
      message["content"] = QString::fromStdString(msg.content);
    } else {
      QJsonArray contentArray;
      contentArray.push_back(QJsonObject{{"type", "text"}, {"text", QString::fromStdString(msg.content)}});
      for (const auto &url : msg.imageDataUrls) {
        contentArray.push_back(QJsonObject{{"type", "image_url"}, {"image_url", QJsonObject{{"url", url}}}});
      }
      message["content"] = contentArray;
    }
    messages.push_back(message);
  }
  request["messages"] = messages;

  return m_client
      .postJson<ChatCompletionResponse>("/chat/completions",
                                        QJsonDocument(request).toJson(QJsonDocument::Compact))
      .then(
          [](const http::Client::Result<ChatCompletionResponse> &res) -> std::expected<QString, std::string> {
            if (!res) { return std::unexpected(res.error()); }
            if (res->choices.empty()) { return std::unexpected("Model returned no choices"); }

            const auto content = QString::fromStdString(res->choices.front().message.content);
            if (content.trimmed().isEmpty()) {
              return std::unexpected(tr("Model returned an empty response").toStdString());
            }

            return content;
          });
}

QFuture<std::expected<QString, std::string>>
AiService::askGeminiNative(const std::vector<ChatMessage> &history) {
  QJsonObject request;
  if (!m_systemPrompt.isEmpty()) {
    QJsonArray systemParts;
    systemParts.push_back(QJsonObject{{"text", m_systemPrompt}});
    request["system_instruction"] = QJsonObject{{"parts", systemParts}};
  }

  QJsonArray contents;
  if (!m_documents.empty()) {
    QJsonArray documentParts;
    documentParts.push_back(QJsonObject{{"text", QString::fromUtf8(DOCUMENTS_INTRO)}});
    for (const auto &document : m_documents) {
      if (document.inlineDataUrl) {
        const auto &dataUrl = *document.inlineDataUrl;
        const auto separator = dataUrl.indexOf(',');
        const auto header = dataUrl.left(separator);
        documentParts.push_back(QJsonObject{{"text", documentHeader(document)}});
        documentParts.push_back(
            QJsonObject{{"inline_data", QJsonObject{{"mime_type", header.mid(5, header.indexOf(';') - 5)},
                                                    {"data", dataUrl.mid(separator + 1)}}}});
      } else {
        documentParts.push_back(
            QJsonObject{{"text", documentHeader(document) + "\n" + QString::fromStdString(document.text)}});
      }
    }
    contents.push_back(QJsonObject{{"role", "user"}, {"parts", documentParts}});
    contents.push_back(QJsonObject{
        {"role", "model"}, {"parts", QJsonArray{QJsonObject{{"text", QString::fromUtf8(DOCUMENTS_ACK)}}}}});
  }
  for (const auto &message : history) {
    QJsonArray parts;
    parts.push_back(QJsonObject{{"text", QString::fromStdString(message.content)}});
    auto appendInlineData = [&parts](const QString &dataUrl) {
      const auto separator = dataUrl.indexOf(',');
      const auto header = dataUrl.left(separator);
      const auto mimeType = header.mid(5, header.indexOf(';') - 5);
      const auto data = dataUrl.mid(separator + 1);
      parts.push_back(QJsonObject{{"inline_data", QJsonObject{{"mime_type", mimeType}, {"data", data}}}});
    };
    std::ranges::for_each(message.imageDataUrls, appendInlineData);
    std::ranges::for_each(message.audioDataUrls, appendInlineData);
    contents.push_back(
        QJsonObject{{"role", message.role == "assistant" ? "model" : "user"}, {"parts", parts}});
  }
  request["contents"] = contents;
  if (m_temperatureEnabled) { request["generationConfig"] = QJsonObject{{"temperature", m_temperature}}; }

  const auto endpoint =
      QString("https://generativelanguage.googleapis.com/v1beta/models/%1:generateContent?key=%2")
          .arg(m_model, m_apiKey);
  return m_client.postJson<GeminiResponse>(endpoint, QJsonDocument(request).toJson(QJsonDocument::Compact))
      .then([](const http::Client::Result<GeminiResponse> &response) -> std::expected<QString, std::string> {
        if (!response) return std::unexpected(response.error());
        if (response->candidates.empty()) return std::unexpected("Model returned no candidates");
        for (const auto &part : response->candidates.front().content.parts) {
          if (part.text && !part.text->empty()) return QString::fromStdString(*part.text);
        }
        return std::unexpected(tr("Model returned an empty response").toStdString());
      });
}
