#include <gtest/gtest.h>

#include <fstream>
#include <string>

#include "bitstreamparser.h"
#include "decoder.h"
#include "nalanalyzer.h"

namespace {

std::string data_path(const char* name) {
  return std::string(TEST_DATA_DIR) + "/" + name;
}

bool exists(const std::string& path) {
  std::ifstream file(path);
  return file.good();
}

}  // namespace

TEST(DecoderTest, OpensMp4) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("sample_720p.mp4"), CodecType::kH264))
      << decoder.LastError();
  EXPECT_NEAR(decoder.FrameRate(), 10.0, 0.01);
  EXPECT_EQ(decoder.width(), 1280);
  EXPECT_EQ(decoder.height(), 720);
  EXPECT_TRUE(decoder.HasTimestamps());
}

TEST(DecoderTest, DecodesFirstFrame) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("sample_720p.mp4"), CodecType::kH264))
      << decoder.LastError();

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  ASSERT_FALSE(frame.image.isNull());
  EXPECT_EQ(frame.image.width(), 1280);
  EXPECT_EQ(frame.image.height(), 720);
  // BGRA output avoids the unaccelerated yuv420p -> rgb24 swscale path.
  EXPECT_EQ(frame.image.format(), QImage::Format_RGB32);
  EXPECT_NEAR(frame.pts_sec, 0.0, 0.001);
}

TEST(DecoderTest, SeeksToFrameTimestamp) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("sample_720p.mp4"), CodecType::kH264))
      << decoder.LastError();

  ASSERT_TRUE(decoder.SeekToFrame(5));
  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  ASSERT_FALSE(frame.image.isNull());
  EXPECT_NEAR(frame.pts_sec, 0.5, 0.01);  // 10 fps
}

TEST(DecoderTest, RawStreamHasNoTimestamps) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "sample stream missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("output.h264"), CodecType::kH264))
      << decoder.LastError();
  EXPECT_FALSE(decoder.HasTimestamps());

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  ASSERT_FALSE(frame.image.isNull());
  EXPECT_EQ(frame.image.width(), 352);
  EXPECT_EQ(frame.image.height(), 288);
}

TEST(DecoderTest, ForwardSmallSeekDecodesOnlyTheGap) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("sample_720p.mp4"), CodecType::kH264))
      << decoder.LastError();

  DecodedFrame first;
  ASSERT_TRUE(decoder.DecodeNextFrame(first));

  ASSERT_TRUE(decoder.SeekToFrame(5));
  const auto stats = decoder.LastSeekStats();
  EXPECT_FALSE(stats.used_container);
  EXPECT_EQ(stats.frames_decoded, 4);

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_NEAR(frame.pts_sec, 0.5, 0.01);  // 10 fps
}

TEST(DecoderTest, BackwardSeekUsesContainerSeek) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(data_path("sample_720p.mp4"), CodecType::kH264))
      << decoder.LastError();

  DecodedFrame frame;
  for (int i = 0; i < 6; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  }

  ASSERT_TRUE(decoder.SeekToFrame(2));
  EXPECT_TRUE(decoder.LastSeekStats().used_container);

  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_NEAR(frame.pts_sec, 0.2, 0.01);
}

TEST(DecoderTest, RawSeekJumpsToPreviousIdr) {
  const std::string path = data_path("output.h264");
  if (!exists(path)) {
    GTEST_SKIP() << "raw fixture missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(path)) << parser.LastError();
  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));

  const auto keyframes =
      FFmpegDecoder::BuildRawKeyframeIndex(parser.NalUnits());
  ASSERT_FALSE(keyframes.empty());

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();
  decoder.SetRawKeyframeIndex(keyframes);

  DecodedFrame frame;
  QImage expected;
  for (int i = 0; i <= 50; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
    if (i == 22) {
      expected = frame.image;
    }
  }
  ASSERT_FALSE(expected.isNull());

  ASSERT_TRUE(decoder.SeekToFrame(22));
  EXPECT_TRUE(decoder.LastSeekStats().used_raw_keyframe);
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_EQ(frame.image, expected);
}

TEST(DecoderTest, BuildsRawKeyframeIndex) {
  std::vector<NALUnit> nals;
  const auto add = [&nals](uint8_t type, uint64_t offset, int frame_index) {
    NALUnit nal;
    nal.codec = CodecType::kH264;
    nal.nal_type = type;
    nal.offset = offset;
    nal.frame_index = frame_index;
    nals.push_back(nal);
  };
  add(7, 100, -1);  // SPS
  add(8, 110, -1);  // PPS
  add(5, 120, 0);   // IDR
  add(1, 500, 1);   // non-IDR slice
  add(5, 900, 30);  // next IDR, no repeated parameter sets
  add(1, 1000, 31);

  const auto keyframes = FFmpegDecoder::BuildRawKeyframeIndex(nals);
  ASSERT_EQ(keyframes.size(), 2u);
  EXPECT_EQ(keyframes[0].frame_index, 0);
  EXPECT_EQ(keyframes[0].byte_offset, 100);
  EXPECT_EQ(keyframes[1].frame_index, 30);
  EXPECT_EQ(keyframes[1].byte_offset, 900);
}

TEST(DecoderTest, BuildsHevcRawKeyframeIndex) {
  std::vector<NALUnit> nals;
  const auto add = [&nals](uint8_t type, uint64_t offset, int frame_index) {
    NALUnit nal;
    nal.codec = CodecType::kH265;
    nal.nal_type = type;
    nal.offset = offset;
    nal.frame_index = frame_index;
    nals.push_back(nal);
  };
  add(32, 100, -1);  // VPS
  add(33, 120, -1);  // SPS
  add(34, 140, -1);  // PPS
  add(19, 160, 0);   // IDR_W_RADL
  add(1, 400, 1);    // TRAIL_R
  add(20, 700, 30);  // IDR_N_LP
  add(21, 900, 60);  // CRA_NUT: also a valid random access point

  const auto keyframes = FFmpegDecoder::BuildRawKeyframeIndex(nals);
  ASSERT_EQ(keyframes.size(), 3u);
  EXPECT_EQ(keyframes[0].frame_index, 0);
  EXPECT_EQ(keyframes[0].byte_offset, 100);
  EXPECT_EQ(keyframes[1].frame_index, 30);
  EXPECT_EQ(keyframes[1].byte_offset, 700);
  EXPECT_EQ(keyframes[2].frame_index, 60);
  EXPECT_EQ(keyframes[2].byte_offset, 900);
}

TEST(DecoderTest, RawHevcSeekJumpsToPreviousRap) {
  const std::string path = data_path("output.h265");
  if (!exists(path)) {
    GTEST_SKIP() << "raw HEVC fixture missing";
  }

  BitstreamParser parser(CodecType::kH265);
  ASSERT_TRUE(parser.ParseFile(path)) << parser.LastError();
  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));
  const auto keyframes =
      FFmpegDecoder::BuildRawKeyframeIndex(parser.NalUnits());
  ASSERT_GE(keyframes.size(), 2u);

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH265)) << decoder.LastError();
  decoder.SetRawKeyframeIndex(keyframes);

  const int target = keyframes[1].frame_index + 2;
  DecodedFrame frame;
  QImage expected;
  for (int i = 0; i <= target + 1; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
    if (i == target) {
      expected = frame.image;
    }
  }
  ASSERT_FALSE(expected.isNull());

  ASSERT_TRUE(decoder.SeekToFrame(target));
  EXPECT_TRUE(decoder.LastSeekStats().used_raw_keyframe);
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_EQ(frame.image, expected);
}

TEST(DecoderTest, RewindToStartKeepsRawIdrIndex) {
  const std::string path = data_path("output.h264");
  if (!exists(path)) {
    GTEST_SKIP() << "raw fixture missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(path)) << parser.LastError();
  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));
  const auto keyframes =
      FFmpegDecoder::BuildRawKeyframeIndex(parser.NalUnits());
  ASSERT_FALSE(keyframes.empty());

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();
  decoder.SetRawKeyframeIndex(keyframes);

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  const QImage first = frame.image;
  for (int i = 1; i <= 50; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  }

  ASSERT_TRUE(decoder.SeekToFrame(0));
  EXPECT_TRUE(decoder.LastSeekStats().rewound);
  EXPECT_TRUE(decoder.HasRawKeyframeIndex());
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_EQ(frame.image, first);

  ASSERT_TRUE(decoder.SeekToFrame(22));
  EXPECT_TRUE(decoder.LastSeekStats().used_raw_keyframe);
}

TEST(DecoderTest, RewindToStartClearsPendingFrame) {
  const std::string path = data_path("sample_720p.mp4");
  if (!exists(path)) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();

  DecodedFrame frame;
  for (int i = 0; i < 6; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  }
  ASSERT_TRUE(decoder.SeekToFrame(2));
  ASSERT_TRUE(decoder.LastSeekStats().used_container);

  ASSERT_TRUE(decoder.SeekToFrame(0));
  EXPECT_TRUE(decoder.LastSeekStats().rewound);
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_NEAR(frame.pts_sec, 0.0, 0.001);
}

TEST(DecoderTest, BuildFrameIndexScansFromStart) {
  const std::string path = data_path("sample_720p.mp4");
  if (!exists(path)) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  // With frame threading disabled the demuxer stays near the current packet,
  // so an index built from the current position would be partial and map
  // frame 2 to frame 8's timestamp.
  qputenv("DIA_THREADS", "1");
  FFmpegDecoder decoder;
  const bool opened = decoder.OpenFile(path, CodecType::kH264);
  qunsetenv("DIA_THREADS");
  ASSERT_TRUE(opened) << decoder.LastError();

  DecodedFrame frame;
  for (int i = 0; i < 6; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  }
  ASSERT_TRUE(decoder.SeekToFrame(2));
  EXPECT_TRUE(decoder.LastSeekStats().used_container);
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_NEAR(frame.pts_sec, 0.2, 0.02);  // frame 2 at 10 fps
}

TEST(DecoderTest, ContainerRewindKeepsFrameIndex) {
  const std::string path = data_path("sample_720p.mp4");
  if (!exists(path)) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();

  DecodedFrame frame;
  for (int i = 0; i < 6; i++) {
    ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  }
  ASSERT_TRUE(decoder.SeekToFrame(2));
  EXPECT_TRUE(decoder.HasFrameIndex());

  ASSERT_TRUE(decoder.SeekToFrame(0));
  EXPECT_TRUE(decoder.LastSeekStats().rewound);
  EXPECT_TRUE(decoder.HasFrameIndex());
}

TEST(DecoderTest, RewindAfterEndOfStream) {
  const std::string path = data_path("output.h264");
  if (!exists(path)) {
    GTEST_SKIP() << "raw fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  const QImage first = frame.image;
  while (decoder.DecodeNextFrame(frame)) {
  }

  ASSERT_TRUE(decoder.SeekToFrame(0));
  EXPECT_TRUE(decoder.LastSeekStats().rewound);
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_EQ(frame.image, first);
}

TEST(DecoderTest, ResetKeepsRawKeyframeIndex) {
  const std::string path = data_path("output.h264");
  if (!exists(path)) {
    GTEST_SKIP() << "raw fixture missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(path)) << parser.LastError();
  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));
  const auto keyframes =
      FFmpegDecoder::BuildRawKeyframeIndex(parser.NalUnits());
  ASSERT_FALSE(keyframes.empty());

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();
  decoder.SetRawKeyframeIndex(keyframes);
  EXPECT_TRUE(decoder.HasRawKeyframeIndex());

  decoder.reset();
  EXPECT_TRUE(decoder.HasRawKeyframeIndex());
  ASSERT_TRUE(decoder.SeekToFrame(22));
  EXPECT_TRUE(decoder.LastSeekStats().used_raw_keyframe);
}

TEST(DecoderTest, SeekCancelCallbackAbortsForwardDecode) {
  const std::string path = data_path("sample_720p.mp4");
  if (!exists(path)) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  FFmpegDecoder decoder;
  ASSERT_TRUE(decoder.OpenFile(path, CodecType::kH264)) << decoder.LastError();

  DecodedFrame frame;
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));  // frame 0

  int checks = 0;
  const auto cancelled = [&checks]() { return ++checks >= 4; };
  EXPECT_FALSE(decoder.SeekToFrame(8, cancelled));
  EXPECT_GE(checks, 4);

  // The decoder is still usable at the next undecoded frame (frame 2).
  ASSERT_TRUE(decoder.SeekToFrame(2));
  ASSERT_TRUE(decoder.DecodeNextFrame(frame));
  EXPECT_NEAR(frame.pts_sec, 0.2, 0.02);
}
