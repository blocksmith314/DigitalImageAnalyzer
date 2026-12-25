#include "decoderservice.h"

#include <vector>

DecoderService::DecoderService(QObject* parent) : QObject(parent) {}

DecoderService::~DecoderService() = default;

QVariantMap DecoderService::Open(const QString& path, int codec,
                                 QVariantList raw_keyframes) {
  QVariantMap result;
  decoder_ = std::make_unique<FFmpegDecoder>();
  if (!decoder_->OpenFile(path.toStdString(), (CodecType)codec)) {
    result["ok"] = false;
    result["error"] = QString::fromStdString(decoder_->LastError());
    decoder_.reset();
    return result;
  }

  if (raw_keyframes.size() >= 2) {
    std::vector<FFmpegDecoder::RawKeyframe> keyframes;
    for (int i = 0; i + 1 < raw_keyframes.size(); i += 2) {
      FFmpegDecoder::RawKeyframe keyframe;
      keyframe.frame_index = raw_keyframes[i].toInt();
      keyframe.byte_offset = raw_keyframes[i + 1].toLongLong();
      keyframes.push_back(keyframe);
    }
    decoder_->SetRawKeyframeIndex(std::move(keyframes));
  }

  result["ok"] = true;
  result["has_timestamps"] = decoder_->HasTimestamps();
  result["frame_rate"] = decoder_->FrameRate();
  result["duration"] = decoder_->DurationSec();
  return result;
}

QVariantMap DecoderService::Close() {
  if (decoder_) {
    decoder_->close();
    decoder_.reset();
  }
  QVariantMap result;
  result["ok"] = true;
  return result;
}

QVariantMap DecoderService::Seek(int frame) {
  QVariantMap result;
  if (!decoder_) {
    result["ok"] = false;
    return result;
  }
  result["ok"] = decoder_->SeekToFrame(frame);
  const FFmpegDecoder::SeekStats stats = decoder_->LastSeekStats();
  result["used_container"] = stats.used_container;
  result["used_raw_keyframe"] = stats.used_raw_keyframe;
  result["rewound"] = stats.rewound;
  result["frames_decoded"] = stats.frames_decoded;
  result["seek_io_ms"] = (qint64)stats.seek_io_ms;
  result["decode_ms"] = (qint64)stats.decode_ms;
  return result;
}

QVariantMap DecoderService::DecodeNext() {
  QVariantMap result;
  if (!decoder_) {
    result["ok"] = false;
    return result;
  }
  DecodedFrame frame;
  if (!decoder_->DecodeNextFrame(frame)) {
    result["ok"] = false;
    return result;
  }
  result["ok"] = true;
  result["image"] = frame.image;
  result["pts"] = frame.pts_sec;
  return result;
}

void DecoderService::RequestSeek(int frame, quint64 generation) {
  const auto cancelled = [this, generation]() {
    return latest_generation_.load(std::memory_order_relaxed) != generation;
  };
  if (cancelled()) {
    return;
  }
  if (!decoder_) {
    emit SeekFailed(frame, generation, QStringLiteral("No decoder"));
    return;
  }

  QString error;
  if (!decoder_->SeekToFrame(frame, cancelled)) {
    if (cancelled()) {
      return;
    }
    error = QString::fromStdString(decoder_->LastError());
    if (error.isEmpty()) {
      error = QStringLiteral("Seek failed");
    }
    emit SeekFailed(frame, generation, error);
    return;
  }
  if (cancelled()) {
    return;
  }

  DecodedFrame decoded;
  if (!decoder_->DecodeNextFrame(decoded)) {
    if (cancelled()) {
      return;
    }
    error = QString::fromStdString(decoder_->LastError());
    if (error.isEmpty()) {
      error = QStringLiteral("Decode failed");
    }
    emit SeekFailed(frame, generation, error);
    return;
  }
  if (cancelled()) {
    return;
  }

  emit FrameReady(frame, generation, decoded.image, decoded.pts_sec);
}
