#ifndef DIA_DECODERSERVICE_H_
#define DIA_DECODERSERVICE_H_

#include <QImage>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <atomic>
#include <memory>

#include "decoder.h"

// Owns the FFmpegDecoder and lives in a worker thread. Playback and setup use
// blocking invocations; slider seeks use RequestSeek() and its queued result
// signals so the GUI thread never waits for the exact frame.
class DecoderService : public QObject {
  Q_OBJECT
 public:
  explicit DecoderService(QObject* parent = nullptr);
  ~DecoderService() override;

  // Thread-safe: called from the GUI thread to make any older RequestSeek
  // return at its next frame/packet boundary.
  void SetLatestGeneration(quint64 generation) {
    latest_generation_.store(generation, std::memory_order_relaxed);
  }

 public slots:
  QVariantMap Open(const QString& path, int codec, QVariantList raw_keyframes);
  QVariantMap Close();
  QVariantMap Seek(int frame);
  QVariantMap DecodeNext();

  // Seeks to frame and decodes it on the worker thread. The caller discards
  // results whose generation is no longer current.
  void RequestSeek(int frame, quint64 generation);

 signals:
  void FrameReady(int frame, quint64 generation, const QImage& image,
                  double pts_sec);
  void SeekFailed(int frame, quint64 generation, const QString& error);

 private:
  std::unique_ptr<FFmpegDecoder> decoder_;
  std::atomic<quint64> latest_generation_{0};
};

#endif  // DIA_DECODERSERVICE_H_
