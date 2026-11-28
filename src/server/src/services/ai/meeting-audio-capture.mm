#include "meeting-audio-capture.hpp"
#include <CoreMedia/CoreMedia.h>
#include <Foundation/Foundation.h>
#include <ScreenCaptureKit/ScreenCaptureKit.h>
#include <QCoreApplication>
#include <QPointer>
#include <algorithm>
#include <cstddef>
#include <vector>

@interface VicinaeMeetingAudioOutput : NSObject <SCStreamOutput, SCStreamDelegate>
- (instancetype)initWithSink:(std::shared_ptr<MeetingAudioCapture::Sink>)sink;
@end

@implementation VicinaeMeetingAudioOutput {
  std::shared_ptr<MeetingAudioCapture::Sink> _sink;
  std::vector<float> _resampled;
}

- (instancetype)initWithSink:(std::shared_ptr<MeetingAudioCapture::Sink>)sink {
  if ((self = [super init])) { _sink = std::move(sink); }
  return self;
}

- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sampleBuffer
                   ofType:(SCStreamOutputType)type {
  if (type != SCStreamOutputTypeAudio || !CMSampleBufferIsValid(sampleBuffer)) return;

  const auto *format =
      CMAudioFormatDescriptionGetStreamBasicDescription(CMSampleBufferGetFormatDescription(sampleBuffer));
  if (!format || !(format->mFormatFlags & kAudioFormatFlagIsFloat) || format->mBitsPerChannel != 32) return;

  std::size_t listSize = 0;
  CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(sampleBuffer, &listSize, nullptr, 0, nullptr,
                                                          nullptr, 0, nullptr);
  if (listSize == 0) return;

  std::vector<std::byte> storage(listSize);
  auto *list = reinterpret_cast<AudioBufferList *>(storage.data());
  CMBlockBufferRef block = nullptr;
  const auto status = CMSampleBufferGetAudioBufferListWithRetainedBlockBuffer(
      sampleBuffer, nullptr, list, listSize, nullptr, nullptr,
      kCMSampleBufferFlag_AudioBufferList_Assure16ByteAlignment, &block);
  if (status != noErr || list->mNumberBuffers == 0) {
    if (block) CFRelease(block);
    return;
  }

  const auto &buffer = list->mBuffers[0];
  const bool interleaved = !(format->mFormatFlags & kAudioFormatFlagIsNonInterleaved);
  const auto stride = interleaved ? std::max<UInt32>(1, buffer.mNumberChannels) : 1;
  const auto *data = static_cast<const float *>(buffer.mData);
  const auto frames = buffer.mDataByteSize / sizeof(float) / stride;
  const double step = format->mSampleRate / MeetingAudioCapture::SAMPLE_RATE;

  _resampled.clear();
  _resampled.reserve(static_cast<std::size_t>(frames / std::max(step, 1.0)) + 1);
  for (double position = 0; position < static_cast<double>(frames); position += step) {
    _resampled.emplace_back(data[static_cast<std::size_t>(position) * stride]);
  }
  CFRelease(block);

  _sink->push(_resampled);
}

- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
  const auto message = QString::fromNSString(error.localizedDescription);
  QMetaObject::invokeMethod(
      QCoreApplication::instance(),
      [sink = _sink, message]() {
        if (!sink->alive || !sink->owner) return;
        emit sink->owner->failed(message);
        sink->owner->stop();
      },
      Qt::QueuedConnection);
}

@end

struct MeetingAudioCapture::Platform {
  SCStream *stream = nil;
  VicinaeMeetingAudioOutput *output = nil;
  dispatch_queue_t queue = nil;
  int generation = 0;
};

MeetingAudioCapture::MeetingAudioCapture(QObject *parent)
    : QObject(parent), m_sink(std::make_shared<Sink>()), m_platform(std::make_unique<Platform>()) {
  m_sink->owner = this;
  m_platform->queue = dispatch_queue_create("com.vicinae.meeting-audio", DISPATCH_QUEUE_SERIAL);
}

MeetingAudioCapture::~MeetingAudioCapture() {
  m_sink->alive = false;
  m_sink->owner = nullptr;
  if (m_platform->stream) [m_platform->stream stopCaptureWithCompletionHandler:nil];
}

bool MeetingAudioCapture::isSupported() { return true; }

void MeetingAudioCapture::start() {
  if (m_running) return;
  setRunning(true);

  {
    std::scoped_lock lock(m_sink->mutex);
    m_sink->pending.clear();
    m_sink->speechSamples = 0;
    m_sink->trailingSilence = 0;
    m_sink->notified = false;
  }

  const int generation = ++m_platform->generation;
  QPointer<MeetingAudioCapture> weak(this);
  auto fail = [weak](NSError *error) {
    const auto message = QString::fromNSString(error.localizedDescription);
    QMetaObject::invokeMethod(
        QCoreApplication::instance(),
        [weak, message]() {
          if (!weak) return;
          emit weak->failed(message);
          weak->setRunning(false);
        },
        Qt::QueuedConnection);
  };

  [SCShareableContent
      getShareableContentExcludingDesktopWindows:YES
                             onScreenWindowsOnly:NO
                               completionHandler:^(SCShareableContent *content, NSError *error) {
                                 if (error || content.displays.count == 0) {
                                   fail(error ?: [NSError errorWithDomain:@"vicinae" code:1 userInfo:nil]);
                                   return;
                                 }

                                 SCDisplay *display = content.displays.firstObject;
                                 dispatch_async(dispatch_get_main_queue(), ^{
                                   if (!weak || !weak->m_running ||
                                       weak->m_platform->generation != generation)
                                     return;

                                   auto *filter = [[SCContentFilter alloc] initWithDisplay:display
                                                                          excludingWindows:@[]];
                                   auto *config = [[SCStreamConfiguration alloc] init];
                                   config.capturesAudio = YES;
                                   config.excludesCurrentProcessAudio = YES;
                                   config.sampleRate = SAMPLE_RATE;
                                   config.channelCount = 1;
                                   config.width = 2;
                                   config.height = 2;
                                   config.minimumFrameInterval = CMTimeMake(1, 1);
                                   config.showsCursor = NO;

                                   auto *output =
                                       [[VicinaeMeetingAudioOutput alloc] initWithSink:weak->m_sink];
                                   auto *stream = [[SCStream alloc] initWithFilter:filter
                                                                     configuration:config
                                                                          delegate:output];
                                   NSError *addError = nil;
                                   [stream addStreamOutput:output
                                                      type:SCStreamOutputTypeAudio
                                        sampleHandlerQueue:weak->m_platform->queue
                                                     error:&addError];
                                   if (!addError) {
                                     [stream addStreamOutput:output
                                                        type:SCStreamOutputTypeScreen
                                          sampleHandlerQueue:weak->m_platform->queue
                                                       error:&addError];
                                   }
                                   if (addError) {
                                     fail(addError);
                                     return;
                                   }

                                   weak->m_platform->stream = stream;
                                   weak->m_platform->output = output;
                                   [stream startCaptureWithCompletionHandler:^(NSError *startError) {
                                     if (startError) fail(startError);
                                   }];
                                 });
                               }];
}

void MeetingAudioCapture::stop() {
  ++m_platform->generation;
  if (m_platform->stream) {
    [m_platform->stream stopCaptureWithCompletionHandler:nil];
    m_platform->stream = nil;
    m_platform->output = nil;
  }
  setRunning(false);
}
