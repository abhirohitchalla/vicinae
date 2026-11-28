#pragma once
#include "command-database.hpp"
#include "config/config.hpp"
#include "preference.hpp"
#include "qml/bridge-view.hpp"
#include "service-registry.hpp"
#include "services/ai/ai-service.hpp"
#include "services/ai/meeting-audio-capture.hpp"
#include "single-view-command-context.hpp"
#include "vicinae.hpp"
#include <QCoreApplication>
#include <QFutureWatcher>
#include <QKeyEvent>
#include <QKeySequence>
#include <QVariantList>
#include <QVariantMap>

/**
 * QObject "bridge" exposed to AskAiView.qml as `host`.
 */
class AiChatView : public FormViewBase {
  Q_OBJECT
  Q_PROPERTY(QVariantList messages READ messages NOTIFY messagesChanged)
  Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
  Q_PROPERTY(QString errorText READ errorText NOTIFY errorChanged)
  Q_PROPERTY(bool imageInputEnabled READ imageInputEnabled NOTIFY imageInputEnabledChanged)
  Q_PROPERTY(QString currentModel READ currentModel NOTIFY currentModelChanged)
  Q_PROPERTY(QVariantList attachedImages READ attachedImages NOTIFY attachedImagesChanged)
  Q_PROPERTY(bool listening READ listening NOTIFY listeningChanged)
  Q_PROPERTY(QVariantList documents READ documents NOTIFY documentsChanged)
  Q_PROPERTY(int documentTokens READ documentTokens NOTIFY documentsChanged)
  Q_PROPERTY(bool listeningSupported READ listeningSupported NOTIFY imageInputEnabledChanged)

public:
  AiChatView();
  QUrl qmlComponentUrl() const override { return QUrl(QStringLiteral("qrc:/Vicinae/AskAiView.qml")); }
  QVariantMap qmlProperties() override { return {{QStringLiteral("host"), QVariant::fromValue(this)}}; }

  QVariantList messages() const { return m_messages; }
  bool loading() const { return m_loading; }
  QString errorText() const { return m_error; }
  bool imageInputEnabled() const;
  QString currentModel() const;
  QVariantList attachedImages() const;
  bool listening() const { return m_capture->running(); }
  bool listeningSupported() const;
  QVariantList documents() const;
  int documentTokens() const;

  Q_INVOKABLE void sendMessage(const QString &text);
  Q_INVOKABLE void clearChat();
  Q_INVOKABLE void attachImage(const QUrl &url);
  Q_INVOKABLE bool pasteImage();
  Q_INVOKABLE void clearAttachedImage(int index);
  Q_INVOKABLE void clearAllAttachedImages();
  Q_INVOKABLE void copyToClipboard(const QString &text);
  Q_INVOKABLE void setGeminiModel(const QString &model);
  Q_INVOKABLE void toggleListening();
  Q_INVOKABLE void addDocuments(const QList<QUrl> &urls);
  Q_INVOKABLE void removeDocument(int index);
  Q_INVOKABLE void answerNow() { answerFromMeeting(true); }

  bool inputFilter(QKeyEvent *event) override;

signals:
  void messagesChanged();
  void loadingChanged();
  void errorChanged();
  void imageInputEnabledChanged();
  void currentModelChanged();
  void attachedImagesChanged();
  void listeningChanged();
  void documentsChanged();

private:
  void appendMessage(const QString &role, const QString &content);
  void setLoading(bool value);
  void setError(const QString &error);
  void answerFromMeeting(bool manual);
  bool addDocument(const QUrl &url);

  MeetingAudioCapture *m_capture;
  bool m_meetingAnswerQueued = false;

  QVariantList m_messages;
  std::vector<AiService::ChatMessage> m_history;
  bool m_loading = false;
  QString m_error;

  struct AttachedImage {
    QString name;
    QUrl preview;
    QString dataUrl;
  };
  std::vector<AttachedImage> m_attachedImages;
};

class AiChatCommand : public BuiltinViewCommand<AiChatView> {
  Q_DECLARE_TR_FUNCTIONS(AiChatCommand)

  QString id() const override { return "ask"; }
  QString name() const override { return tr("Ask AI"); }
  QString description() const override {
    return tr("Chat with your local AI model (Qwen Coder via oMLX, etc)");
  }
  bool isFallback() const override { return false; }
  ImageURL iconUrl() const override {
    return ImageURL::builtin(BuiltinIcon::Stars).setBackgroundTint(Omnicast::ACCENT_COLOR);
  }
};

class AiExtension : public BuiltinCommandRepository {
  Q_DECLARE_TR_FUNCTIONS(AiExtension)

public:
  QString id() const override { return "ai"; }
  QString displayName() const override { return tr("AI"); }
  QString description() const override { return tr("Chat with a local, OpenAI-compatible AI model"); }
  ImageURL iconUrl() const override {
    return ImageURL::builtin(BuiltinIcon::Stars).setBackgroundTint(Omnicast::ACCENT_COLOR);
  }

  AiExtension() { registerCommand<AiChatCommand>(); }

  std::vector<Preference> preferences() const override {
    auto provider =
        Preference::makeDropdown("provider", {{tr("OpenAI-compatible"), "openai"}, {tr("Gemini"), "gemini"}});
    provider.setTitle(tr("AI provider"));
    provider.setDescription(tr("Set automatically to Gemini when a Gemini API key is provided."));
    provider.setDefaultValue("openai");

    auto baseUrl = Preference::makeText("baseUrl");
    baseUrl.setTitle(tr("API base URL"));
    baseUrl.setDescription(tr("Used only with OpenAI-compatible. For example: http://127.0.0.1:8080/v1"));
    baseUrl.setDefaultValue("http://127.0.0.1:8080/v1");

    auto model = Preference::makeText("model");
    model.setTitle(tr("Model name"));
    model.setDescription(tr("Model identifier as reported by your local server, e.g. qwen2.5-coder-32b"));
    model.setDefaultValue("qwen2.5-coder");

    auto systemPrompt = Preference::makeText("systemPrompt");
    systemPrompt.setTitle(tr("System prompt"));
    systemPrompt.setRequired(false);
    systemPrompt.setDefaultValue("You are a helpful assistant embedded in a desktop launcher. Be concise.");

    auto apiKey = Preference::makePassword("apiKey");
    apiKey.setTitle(tr("API key"));
    apiKey.setDescription(tr("Optional bearer token for servers that require authentication."));
    apiKey.setRequired(false);

    auto geminiApiKey = Preference::makePassword("geminiApiKey");
    geminiApiKey.setTitle(tr("Gemini API key"));
    geminiApiKey.setDescription(
        tr("When provided, Gemini is used instead of the local OpenAI-compatible server."));
    geminiApiKey.setRequired(false);

    auto geminiModel =
        Preference::makeDropdown("geminiModel", {{tr("Gemini 3.8 Flash"), "gemini-3.8-flash"},
                                                 {tr("Gemini 3.7 Flash"), "gemini-3.7-flash"},
                                                 {tr("Gemini 3.6 Flash"), "gemini-3.6-flash"},
                                                 {tr("Gemini 3.5 Flash"), "gemini-3.5-flash"},
                                                 {tr("Gemini 3.5 Flash-Lite"), "gemini-3.5-flash-lite"},
                                                 {tr("Gemini 3.1 Pro Preview"), "gemini-3.1-pro-preview"},
                                                 {tr("Gemini 3.1 Flash-Lite"), "gemini-3.1-flash-lite"},
                                                 {tr("Gemini 2.5 Pro"), "gemini-2.5-pro"},
                                                 {tr("Gemini 2.5 Flash"), "gemini-2.5-flash"},
                                                 {tr("Gemini 2.5 Flash-Lite"), "gemini-2.5-flash-lite"}});
    geminiModel.setTitle(tr("Gemini model"));
    geminiModel.setDescription(tr("Used whenever a Gemini API key is provided."));
    geminiModel.setDefaultValue("gemini-3.6-flash");

    auto temperature = Preference::makeText("temperature");
    temperature.setTitle(tr("Temperature"));
    temperature.setDescription(tr("Controls response variety. Use a value between 0 and 2."));
    temperature.setDefaultValue("0.3");

    return {provider, baseUrl, model, systemPrompt, apiKey, geminiApiKey, geminiModel, temperature};
  }

  void initialized(const QJsonObject &value) const override { preferenceValuesChanged(value); }

  void preferenceValuesChanged(const QJsonObject &value) const override {
    auto *svc = AiService::instance();
    const auto geminiApiKey = value.value("geminiApiKey").toString();
    const auto usesGemini = !geminiApiKey.isEmpty();
    const auto provider = value.value("provider").toString();

    if (usesGemini && provider != "gemini") {
      ServiceRegistry::instance()->config()->mergeProviderWithUser(
          id().toStdString(), {.preferences = glz::generic::object_t{{"provider", "gemini"}}});
    }

    if (usesGemini) {
      svc->setBaseUrl("https://generativelanguage.googleapis.com/v1beta/openai");
      const auto geminiModel = value.value("geminiModel").toString();
      if (!geminiModel.isEmpty()) svc->setModel(geminiModel);
      svc->setTemperatureEnabled(!geminiModel.startsWith("gemini-3."));
      svc->setGeminiMode(true);
      svc->setApiKey(geminiApiKey);
    } else {
      if (auto v = value.value("baseUrl").toString(); !v.isEmpty()) svc->setBaseUrl(v);
      if (auto v = value.value("model").toString(); !v.isEmpty()) svc->setModel(v);
      svc->setTemperatureEnabled(true);
      svc->setGeminiMode(false);
      svc->setApiKey(value.value("apiKey").toString());
    }
    svc->setImageInputEnabled(usesGemini);

    svc->setSystemPrompt(value.value("systemPrompt").toString());

    bool validTemperature = false;
    const auto temperature = value.value("temperature").toString().toDouble(&validTemperature);
    if (validTemperature && temperature >= 0.0 && temperature <= 2.0) svc->setTemperature(temperature);
  }
};
