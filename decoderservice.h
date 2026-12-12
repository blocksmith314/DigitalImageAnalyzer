#ifndef DIA_DECODERSERVICE_H_
#define DIA_DECODERSERVICE_H_

#include <QImage>
#include <QObject>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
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
};

#endif  // DIA_DECODERSERVICE_H_
