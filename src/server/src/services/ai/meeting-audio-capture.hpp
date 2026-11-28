#pragma once
#include <QByteArray>
#include <QObject>
#include <QString>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

/**
 * Captures system audio output (the other participants of a Meet/Zoom call) and
 * detects when a speaker pauses, so the captured clip can be sent to the model.
 */
class MeetingAudioCapture : public QObject {
  Q_OBJECT

signals:
  void runningChanged();
  void failed(const QString &message);
  void utteranceEnded();

public:
  static constexpr int SAMPLE_RATE = 16000;

  explicit MeetingAudioCapture(QObject *parent = nullptr);
  ~MeetingAudioCapture() override;

  static bool isSupported();

  bool running() const { return m_running; }
  void start();
  void stop();

  /**
   * Returns the audio captured since the previous call as a 16 kHz mono WAV file,
   * or an empty array if it does not contain enough speech to be worth sending.
   */
  QByteArray takePendingWav();

  /**
   * Shared between the main thread and the capture callback queue.
   */
  struct Sink : std::enable_shared_from_this<Sink> {
    void push(std::span<const float> samples);

    std::mutex mutex;
    std::vector<std::int16_t> pending;
    std::size_t speechSamples = 0;
    std::size_t trailingSilence = 0;
    bool notified = false;
    std::atomic<bool> alive = true;
    MeetingAudioCapture *owner = nullptr;
  };

private:
  void setRunning(bool value);

  struct Platform;

  std::shared_ptr<Sink> m_sink;
  std::unique_ptr<Platform> m_platform;
  bool m_running = false;
};
