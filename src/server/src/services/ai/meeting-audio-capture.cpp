#include "meeting-audio-capture.hpp"
#include <QCoreApplication>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>

namespace {

constexpr float SPEECH_RMS_THRESHOLD = 0.008F;
constexpr std::size_t MIN_SPEECH_SAMPLES = MeetingAudioCapture::SAMPLE_RATE * 1;
constexpr std::size_t END_OF_UTTERANCE_SILENCE = MeetingAudioCapture::SAMPLE_RATE * 3 / 2;
constexpr std::size_t MAX_PENDING_SAMPLES = MeetingAudioCapture::SAMPLE_RATE * 90;
constexpr std::size_t WAV_HEADER_SIZE = 44;

void appendLe32(QByteArray &out, std::uint32_t value) {
  std::array<char, 4> bytes{};
  qToLittleEndian(value, bytes.data());
  out.append(bytes.data(), bytes.size());
}

void appendLe16(QByteArray &out, std::uint16_t value) {
  std::array<char, 2> bytes{};
  qToLittleEndian(value, bytes.data());
  out.append(bytes.data(), bytes.size());
}

QByteArray makeWav(std::span<const std::int16_t> samples) {
  const auto dataSize = static_cast<std::uint32_t>(samples.size_bytes());
  QByteArray wav;
  wav.reserve(static_cast<qsizetype>(WAV_HEADER_SIZE + dataSize));
  wav.append("RIFF");
  appendLe32(wav, 36 + dataSize);
  wav.append("WAVEfmt ");
  appendLe32(wav, 16);
  appendLe16(wav, 1);
  appendLe16(wav, 1);
  appendLe32(wav, MeetingAudioCapture::SAMPLE_RATE);
  appendLe32(wav, MeetingAudioCapture::SAMPLE_RATE * 2);
  appendLe16(wav, 2);
  appendLe16(wav, 16);
  wav.append("data");
  appendLe32(wav, dataSize);
  for (const auto sample : samples) {
    appendLe16(wav, static_cast<std::uint16_t>(sample));
  }
  return wav;
}

} // namespace

void MeetingAudioCapture::Sink::push(std::span<const float> samples) {
  if (samples.empty()) return;

  float sumSquares = 0;
  for (const auto sample : samples) {
    sumSquares += sample * sample;
  }
  const bool isSpeech = std::sqrt(sumSquares / static_cast<float>(samples.size())) > SPEECH_RMS_THRESHOLD;

  bool shouldNotify = false;
  {
    std::scoped_lock lock(mutex);
    pending.reserve(pending.size() + samples.size());
    for (const auto sample : samples) {
      pending.emplace_back(static_cast<std::int16_t>(std::clamp(sample, -1.0F, 1.0F) * 32767.0F));
    }
    if (pending.size() > MAX_PENDING_SAMPLES) {
      pending.erase(pending.begin(),
                    pending.begin() + static_cast<std::ptrdiff_t>(pending.size() - MAX_PENDING_SAMPLES));
    }

    if (isSpeech) {
      speechSamples += samples.size();
      trailingSilence = 0;
      notified = false;
    } else {
      trailingSilence += samples.size();
    }

    if (!notified && speechSamples >= MIN_SPEECH_SAMPLES && trailingSilence >= END_OF_UTTERANCE_SILENCE) {
      notified = true;
      shouldNotify = true;
    }
  }

  if (!shouldNotify) return;

  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [self = shared_from_this()]() {
        if (self->alive && self->owner) emit self->owner->utteranceEnded();
      },
      Qt::QueuedConnection);
}

QByteArray MeetingAudioCapture::takePendingWav() {
  std::vector<std::int16_t> samples;
  std::size_t speech = 0;
  {
    std::scoped_lock lock(m_sink->mutex);
    samples = std::move(m_sink->pending);
    m_sink->pending.clear();
    speech = m_sink->speechSamples;
    m_sink->speechSamples = 0;
    m_sink->trailingSilence = 0;
  }
  if (speech < MIN_SPEECH_SAMPLES / 2) return {};
  return makeWav(samples);
}

void MeetingAudioCapture::setRunning(bool value) {
  if (m_running == value) return;
  m_running = value;
  emit runningChanged();
}

#ifndef Q_OS_MACOS

struct MeetingAudioCapture::Platform {};

MeetingAudioCapture::MeetingAudioCapture(QObject *parent)
    : QObject(parent), m_sink(std::make_shared<Sink>()) {
  m_sink->owner = this;
}

MeetingAudioCapture::~MeetingAudioCapture() { m_sink->alive = false; }

bool MeetingAudioCapture::isSupported() { return false; }

void MeetingAudioCapture::start() {
  emit failed(tr("Listening to meetings is only supported on macOS for now."));
}

void MeetingAudioCapture::stop() { setRunning(false); }

#endif
