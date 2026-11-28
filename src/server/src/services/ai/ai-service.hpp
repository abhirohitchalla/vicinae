#pragma once
#include "internal/http-client.hpp"
#include <QObject>
#include <QFuture>
#include <optional>
#include <expected>
#include <string>
#include <vector>

/**
 * Talks to any OpenAI-compatible /v1/chat/completions endpoint
 * (oMLX, LM Studio, llama.cpp's llama-server, Ollama's OpenAI shim, etc).
 * Configured through AiExtension's preferences.
 */
class AiService : public QObject {
  Q_OBJECT

public:
  struct ChatMessage {
    std::string role; // "system" | "user" | "assistant"
    std::string content;
    std::vector<QString> imageDataUrls;
    std::vector<QString> audioDataUrls;
  };

  /**
   * Reference material included with every request, kept for the lifetime of the app.
   * Holds either extracted text or, for documents without a text layer, the raw file as a data URL.
   */
  struct ContextDocument {
    QString name;
    std::string text;
    std::optional<QString> inlineDataUrl;
    std::size_t estimatedTokens = 0;
  };

  static AiService *instance();

  void setBaseUrl(const QString &url);
  void setModel(const QString &model);
  void setSystemPrompt(const QString &prompt);
  void setApiKey(const QString &apiKey);
  void setTemperature(double temperature);
  void setTemperatureEnabled(bool enabled);
  void setImageInputEnabled(bool enabled);
  void setGeminiMode(bool enabled);

  bool imageInputEnabled() const { return m_imageInputEnabled; }
  bool geminiMode() const { return m_geminiMode; }

  const std::vector<ContextDocument> &documents() const { return m_documents; }
  void addDocument(ContextDocument document);
  void removeDocument(std::size_t index);
  std::size_t documentsTextSize() const;
  std::size_t documentsInlineSize() const;

  QString baseUrl() const { return m_baseUrl; }
  QString model() const { return m_model; }

  /**
   * Sends the full conversation (already includes the new user turn) and
   * resolves with the assistant's reply text, or an error string.
   */
  QFuture<std::expected<QString, std::string>> ask(const std::vector<ChatMessage> &history);

signals:
  void imageInputEnabledChanged();
  void modelChanged();
  void documentsChanged();

private:
  struct ChatChoiceMessage {
    std::string role;
    std::string content;
  };
  struct ChatChoice {
    ChatChoiceMessage message;
  };
  struct ChatCompletionResponse {
    std::vector<ChatChoice> choices;
  };
  struct GeminiPart {
    std::optional<std::string> text;
  };
  struct GeminiContent {
    std::vector<GeminiPart> parts;
  };
  struct GeminiCandidate {
    GeminiContent content;
  };
  struct GeminiResponse {
    std::vector<GeminiCandidate> candidates;
  };

  AiService();
  QFuture<std::expected<QString, std::string>> askOnce(const std::vector<ChatMessage> &history);
  QFuture<std::expected<QString, std::string>> askGeminiNative(const std::vector<ChatMessage> &history);

  http::Client m_client;
  QString m_baseUrl = "http://127.0.0.1:8080/v1";
  QString m_model = "qwen2.5-coder";
  QString m_systemPrompt = "You are a helpful assistant embedded in a desktop launcher. Be concise.";
  double m_temperature = 0.3;
  bool m_temperatureEnabled = true;
  bool m_imageInputEnabled = false;
  bool m_geminiMode = false;
  QString m_apiKey;
  std::vector<ContextDocument> m_documents;
};
