#include <gtest/gtest.h>

#include <QApplication>
#include <QComboBox>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFocusEvent>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QSignalSpy>
#include <QSlider>
#include <QSpinBox>
#include <QSplitter>
#include <QStatusBar>
#include <QTest>
#include <QTreeView>
#include <QUrl>
#include <fstream>
#include <string>

#include "audio.h"
#include "bitstreamparser.h"
#include "framecache.h"
#include "mainwindow.h"
#include "nalanalyzer.h"
#include "nallistmodel.h"

namespace {

std::string data_path(const char* name) {
  return std::string(TEST_DATA_DIR) + "/" + name;
}

bool exists(const std::string& path) {
  std::ifstream file(path);
  return file.good();
}

QLabel* frameLabel(MainWindow& window) {
  for (QLabel* label : window.findChildren<QLabel*>()) {
    if (label->text().startsWith("Frame:")) {
      return label;
    }
  }
  return nullptr;
}

QLabel* videoLabel(MainWindow& window) {
  for (QLabel* label : window.findChildren<QLabel*>()) {
    if (label->toolTip().contains("fullscreen")) {
      return label;
    }
  }
  return nullptr;
}

QPushButton* buttonWithText(MainWindow& window, const QString& text) {
  for (QPushButton* button : window.findChildren<QPushButton*>()) {
    if (button->text() == text) {
      return button;
    }
  }
  return nullptr;
}

QPushButton* playButton(MainWindow& window) {
  if (QPushButton* pause = buttonWithText(window, "Pause")) {
    return pause;
  }
  return buttonWithText(window, "Play");
}

QWidget* fullscreenWindow(MainWindow& window) {
  for (QWidget* widget : QApplication::topLevelWidgets()) {
    if (widget != &window && widget->isVisible() &&
        (widget->windowFlags() & Qt::FramelessWindowHint)) {
      return widget;
    }
  }
  return nullptr;
}

void enablePerfLog(MainWindow& window) {
  for (QAction* menu_action : window.menuBar()->actions()) {
    if (menu_action->menu() == nullptr) {
      continue;
    }
    for (QAction* entry : menu_action->menu()->actions()) {
      if (entry->text().contains("Performance log")) {
        entry->setChecked(true);
      }
    }
  }
  QApplication::processEvents();
}

}  // namespace

TEST(NalListModelTest, ReportsMetadata) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "sample stream missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(data_path("output.h264"))) << parser.LastError();

  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));

  NalListModel model;
  model.SetNalUnits(&parser.NalUnits());

  EXPECT_EQ(model.rowCount(QModelIndex()), 169);
  EXPECT_EQ(model.columnCount(QModelIndex()), 8);
  EXPECT_EQ(model.headerData(0, Qt::Horizontal, Qt::DisplayRole).toString(),
            "#");
  EXPECT_EQ(model.headerData(7, Qt::Horizontal, Qt::DisplayRole).toString(),
            "PTS");

  EXPECT_EQ(model.data(model.index(0, 1), Qt::DisplayRole).toInt(), 7);
  EXPECT_EQ(model.data(model.index(0, 2), Qt::DisplayRole).toString(), "SPS");
  EXPECT_EQ(model.data(model.index(3, 5), Qt::DisplayRole).toString(),
            "I");  // IDR slice
}

TEST(NalListModelTest, MapsFramesToRows) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "sample stream missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(data_path("output.h264"))) << parser.LastError();

  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));

  NalListModel model;
  model.SetNalUnits(&parser.NalUnits());

  const int first_frame = model.FirstRowForFrame(0);
  ASSERT_GE(first_frame, 0);
  EXPECT_GT(model.FirstRowForFrame(1), first_frame);
  EXPECT_EQ(model.FirstRowForFrame(-1), -1);
  EXPECT_EQ(model.FirstRowForFrame(1000000), -1);
}

TEST(NalListModelTest, HighlightEmitsOnlyWhenFrameChanges) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "sample stream missing";
  }

  BitstreamParser parser(CodecType::kH264);
  ASSERT_TRUE(parser.ParseFile(data_path("output.h264"))) << parser.LastError();

  NALAnalyzer analyzer;
  ASSERT_TRUE(analyzer.AnalyzeAll(parser));

  NalListModel model;
  model.SetNalUnits(&parser.NalUnits());
  QSignalSpy spy(&model, &QAbstractItemModel::dataChanged);

  model.SetHighlightedFrame(0);
  EXPECT_EQ(spy.count(), 1);

  model.SetHighlightedFrame(0);  // same frame: no extra signal
  EXPECT_EQ(spy.count(), 1);

  // Switching frames repaints the old and the new frame rows.
  model.SetHighlightedFrame(1);
  EXPECT_EQ(spy.count(), 3);
}

TEST(MainWindowTest, LoadsFileAndUpdatesViews) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  EXPECT_TRUE(window.windowTitle().contains("sample_720p.mp4"));

  auto* tree = window.findChild<QTreeView*>();
  ASSERT_NE(tree, nullptr);
  ASSERT_NE(tree->model(), nullptr);
  EXPECT_GT(tree->model()->rowCount(), 0);
  EXPECT_EQ(tree->model()->columnCount(), 8);

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  EXPECT_EQ(slider->minimum(), 0);
  EXPECT_EQ(slider->maximum(), 9);  // 10 frames

  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  EXPECT_EQ(label->text(), "Frame: 1 / 10");

  bool status_has_nal_count = false;
  for (QLabel* statusLabel : window.statusBar()->findChildren<QLabel*>()) {
    if (statusLabel->text().contains("NAL units")) {
      status_has_nal_count = true;
    }
  }
  EXPECT_TRUE(status_has_nal_count);
}

TEST(MainWindowTest, HasHelpMenu) {
  MainWindow window;
  bool has_help = false;
  for (QAction* action : window.menuBar()->actions()) {
    if (action->text().contains("Help")) {
      has_help = true;
    }
  }
  EXPECT_TRUE(has_help);
}

TEST(MainWindowTest, HelpMenuHasEntries) {
  MainWindow window;
  QMenu* help = nullptr;
  for (QAction* action : window.menuBar()->actions()) {
    if (action->text().contains("Help")) {
      help = action->menu();
    }
  }
  ASSERT_NE(help, nullptr);
  QStringList entries;
  for (QAction* action : help->actions()) {
    entries << action->text();
  }
  EXPECT_TRUE(entries.contains("Keyboard Shortcuts"));
  EXPECT_TRUE(entries.contains("Documentation"));
  EXPECT_TRUE(entries.contains("Report an Issue"));
}

TEST(MainWindowTest, PerformanceLogTogglesAndRecords) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "H.264 fixture missing";
  }

  QSettings().setValue("perfLogVisible", false);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  auto* dock = window.findChild<QDockWidget*>("perfLogDock");
  ASSERT_NE(dock, nullptr);
  EXPECT_FALSE(dock->isVisible());

  QAction* action = nullptr;
  for (QAction* menu_action : window.menuBar()->actions()) {
    if (menu_action->menu() == nullptr) {
      continue;
    }
    for (QAction* entry : menu_action->menu()->actions()) {
      if (entry->text().contains("Performance log")) {
        action = entry;
      }
    }
  }
  ASSERT_NE(action, nullptr);
  action->setChecked(true);
  QApplication::processEvents();
  EXPECT_TRUE(dock->isVisible());

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("output.h264"))));
  QApplication::processEvents();

  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  EXPECT_TRUE(log->toPlainText().contains("open"))
      << log->toPlainText().toStdString();
  EXPECT_TRUE(log->toPlainText().contains("total="));

  action->setChecked(false);
  QApplication::processEvents();
  EXPECT_FALSE(dock->isVisible());
  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, ProgressModeSwitchesToTime) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* combo = window.findChild<QComboBox*>("progressMode");
  ASSERT_NE(combo, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);

  combo->setCurrentIndex(1);
  QApplication::processEvents();
  EXPECT_TRUE(label->text().contains(":")) << label->text().toStdString();
  EXPECT_TRUE(label->text().contains("/")) << label->text().toStdString();

  combo->setCurrentIndex(0);
  QApplication::processEvents();
  EXPECT_EQ(label->text(), "Frame: 1 / 10");
}

TEST(MainWindowTest, OpensFileByDrop) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "H.264 fixture missing";
  }

  MainWindow window;
  window.show();

  QMimeData mime;
  mime.setUrls(
      {QUrl::fromLocalFile(QString::fromStdString(data_path("output.h264")))});

#if QT_VERSION >= QT_VERSION_CHECK(6, 9, 0)
  QDragEnterEvent enter(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton,
                        Qt::NoModifier);
#else
  QDragEnterEvent enter(QPoint(10, 10), Qt::CopyAction, &mime, Qt::LeftButton,
                        Qt::NoModifier);
#endif
  QApplication::sendEvent(&window, &enter);
  EXPECT_TRUE(enter.isAccepted());

  QDropEvent drop(QPointF(10, 10), Qt::CopyAction, &mime, Qt::LeftButton,
                  Qt::NoModifier);
  QApplication::sendEvent(&window, &drop);
  QApplication::processEvents();

  EXPECT_TRUE(window.windowTitle().contains("output.h264"));
}

TEST(MainWindowTest, StepForwardUsesSpinBoxValue) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* step = window.findChild<QSpinBox*>();
  ASSERT_NE(step, nullptr);
  step->setValue(3);

  QTest::keyClick(&window, Qt::Key_Right);
  QApplication::processEvents();

  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  EXPECT_TRUE(label->text().contains("Frame: 4 / 10"))
      << label->text().toStdString();
  QTRY_VERIFY_WITH_TIMEOUT(label->text() == "Frame: 4 / 10", 5000);

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  EXPECT_EQ(slider->value(), 3);
}

TEST(MainWindowTest, SpaceTogglesPlayback) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  QTest::keyClick(&window, Qt::Key_Space);
  QApplication::processEvents();
  QPushButton* button = playButton(window);
  ASSERT_NE(button, nullptr);
  EXPECT_EQ(button->text(), "Pause");

  QTest::keyClick(&window, Qt::Key_Space);
  QApplication::processEvents();
  EXPECT_EQ(button->text(), "Play");
}

TEST(MainWindowTest, BothPanelsHaveEqualWidth) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  QList<QSplitter*> horizontal;
  for (QSplitter* splitter : window.findChildren<QSplitter*>()) {
    if (splitter->orientation() == Qt::Horizontal) {
      horizontal.append(splitter);
    }
  }
  ASSERT_EQ(horizontal.size(), 2);
  EXPECT_EQ(horizontal[0]->sizes(), horizontal[1]->sizes());
}

TEST(MainWindowTest, DoubleClickEntersFullscreenAndEscapeLeaves) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  MainWindow window;
  window.show();
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  QLabel* video = nullptr;
  for (QLabel* label : window.findChildren<QLabel*>()) {
    if (label->toolTip().contains("fullscreen")) {
      video = label;
    }
  }
  ASSERT_NE(video, nullptr);

  QTest::mouseDClick(video, Qt::LeftButton, Qt::NoModifier,
                     video->rect().center());
  QApplication::processEvents();

  QWidget* full = fullscreenWindow(window);
  ASSERT_NE(full, nullptr);
  EXPECT_TRUE(full->isVisible());

  QTest::keyClick(full, Qt::Key_Escape);
  QApplication::processEvents();
  EXPECT_FALSE(full->isVisible());
}

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM")) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
  }
  QApplication app(argc, argv);
  return RUN_ALL_TESTS();
}

TEST(FrameCacheTest, EvictsLeastRecentlyUsed) {
  FrameCache cache(900);  // room for two 10x10 RGB32 frames
  const QImage a(10, 10, QImage::Format_RGB32);
  const QImage b(10, 10, QImage::Format_RGB32);
  const QImage c(10, 10, QImage::Format_RGB32);

  cache.Insert(1, a, 0.1);
  cache.Insert(2, b, 0.2);
  ASSERT_NE(cache.Find(1), nullptr);  // touch 1, now 2 is the oldest
  cache.Insert(3, c, 0.3);

  EXPECT_EQ(cache.Find(2), nullptr);
  EXPECT_NE(cache.Find(1), nullptr);
  EXPECT_NE(cache.Find(3), nullptr);
  EXPECT_GT(cache.HitCount(), 0u);
  EXPECT_GT(cache.MissCount(), 0u);
}

TEST(MainWindowTest, SliderValueWithoutPressDecodesImmediately) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  // Groove clicks and keyboard/wheel changes do not emit sliderPressed, so
  // they still decode immediately.
  slider->setValue(2);
  QApplication::processEvents();

  EXPECT_FALSE(indicator->isVisible());
  EXPECT_EQ(label->text(), "Frame: 3 / 10");
  EXPECT_TRUE(log->toPlainText().contains("frame=2"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(FrameCacheTest, PeekDoesNotAffectLruOrStats) {
  FrameCache cache(900);  // room for two 10x10 RGB32 frames
  const QImage a(10, 10, QImage::Format_RGB32);
  const QImage b(10, 10, QImage::Format_RGB32);
  const QImage c(10, 10, QImage::Format_RGB32);

  cache.Insert(1, a, 0.1);
  cache.Insert(2, b, 0.2);
  const std::size_t hits = cache.HitCount();
  const std::size_t misses = cache.MissCount();

  EXPECT_NE(cache.Peek(1), nullptr);
  EXPECT_EQ(cache.Peek(3), nullptr);
  EXPECT_EQ(cache.HitCount(), hits);
  EXPECT_EQ(cache.MissCount(), misses);

  // Peek(1) must not promote 1, so inserting 3 evicts 1.
  cache.Insert(3, c, 0.3);
  EXPECT_EQ(cache.Peek(1), nullptr);
  EXPECT_NE(cache.Peek(2), nullptr);
}

TEST(MainWindowTest, CacheServesRevisitedFrames) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "H.264 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  // Enable the log through the UI action: QSettings defaults are not reliable
  // in the offscreen test app on every platform.
  for (QAction* menu_action : window.menuBar()->actions()) {
    if (menu_action->menu() == nullptr) {
      continue;
    }
    for (QAction* entry : menu_action->menu()->actions()) {
      if (entry->text().contains("Performance log")) {
        entry->setChecked(true);
      }
    }
  }
  QApplication::processEvents();

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("output.h264"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  slider->setValue(1);
  QApplication::processEvents();
  slider->setValue(0);
  QApplication::processEvents();

  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  EXPECT_TRUE(log->toPlainText().contains("cache"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, CacheHitSeeksAudio) {
  if (!exists(data_path("sample_av.mp4"))) {
    GTEST_SKIP() << "audio fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_av.mp4"))));
  QApplication::processEvents();

  auto* audio = window.findChild<AudioPlayer*>();
  ASSERT_NE(audio, nullptr);
  ASSERT_TRUE(audio->HasAudio());

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  const int mid = qMax(1, slider->maximum() / 2);
  const int later = qMin(slider->maximum(), mid + 2);
  ASSERT_GT(later, mid) << "fixture too short";

  slider->setValue(mid);
  QApplication::processEvents();
  const double position_at_mid = audio->SeekPositionSec();
  EXPECT_GT(position_at_mid, 0.0);

  slider->setValue(later);
  QApplication::processEvents();
  EXPECT_NE(audio->SeekPositionSec(), position_at_mid);

  // Returning to the cached frame must seek audio back as well.
  slider->setValue(mid);
  QApplication::processEvents();
  EXPECT_DOUBLE_EQ(audio->SeekPositionSec(), position_at_mid);
}

TEST(MainWindowTest, PlayAfterCacheHitResyncsDecoder) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 3);

  slider->setValue(1);
  QApplication::processEvents();
  slider->setValue(3);
  QApplication::processEvents();
  slider->setValue(1);  // cache hit: decoder position is now stale
  QApplication::processEvents();

  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  ASSERT_TRUE(log->toPlainText().contains("cache"))
      << log->toPlainText().toStdString();

  QPushButton* play = buttonWithText(window, "Play");
  ASSERT_NE(play, nullptr);
  play->click();
  QApplication::processEvents();

  const QString text = log->toPlainText();
  EXPECT_TRUE(text.contains("resync")) << text.toStdString();
  EXPECT_TRUE(text.contains("target=2")) << text.toStdString();

  if (QPushButton* pause = buttonWithText(window, "Pause")) {
    pause->click();
    QApplication::processEvents();
  }
  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, SeekDragShowsFeedbackAndDecodesOnRelease) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 3);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  // isSliderDown() is only set by real mouse input, so drive the slider
  // signals directly.
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(1);
  slider->setValue(2);
  slider->setValue(3);

  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(indicator->text().contains("frame 4"))
      << indicator->text().toStdString();
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  // The exact frame now arrives asynchronously.
  EXPECT_TRUE(indicator->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!indicator->isVisible(), 5000);
  EXPECT_EQ(label->text(), "Frame: 4 / 10");

  const QString perf_text = log->toPlainText();
  EXPECT_TRUE(perf_text.contains("async")) << perf_text.toStdString();
  EXPECT_TRUE(perf_text.contains("frame=3")) << perf_text.toStdString();
  EXPECT_FALSE(perf_text.contains("frame=1")) << perf_text.toStdString();
  EXPECT_FALSE(perf_text.contains("frame=2")) << perf_text.toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, SeekDragDoesNotDecodeUntilRelease) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);
  QTest::qWait(200);  // longer than a typical debounce; must not decode

  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();
  EXPECT_FALSE(log->toPlainText().contains("frame=2"));

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  EXPECT_TRUE(indicator->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!indicator->isVisible(), 5000);

  EXPECT_EQ(label->text(), "Frame: 3 / 10");
  QTRY_VERIFY_WITH_TIMEOUT(log->toPlainText().contains("async"), 5000);
  EXPECT_EQ(log->toPlainText().count("frame=2"), 1);

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, SeekDragWhilePlayingShowsPendingFeedback) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);

  QPushButton* play = buttonWithText(window, "Play");
  ASSERT_NE(play, nullptr);
  play->click();
  QApplication::processEvents();
  ASSERT_NE(buttonWithText(window, "Pause"), nullptr);

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);

  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();
  EXPECT_TRUE(label->text().contains("3 / 10")) << label->text().toStdString();

  // Playback ticks run during the drag; they must not overwrite the pending
  // target label or hide the overlay.
  QTest::qWait(120);
  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  EXPECT_TRUE(indicator->isVisible());
  QTRY_VERIFY_WITH_TIMEOUT(!indicator->isVisible(), 5000);
  EXPECT_FALSE(label->text().contains("decoding"))
      << label->text().toStdString();
  // Playback resumes automatically after the exact frame arrives.
  EXPECT_NE(buttonWithText(window, "Pause"), nullptr);

  if (QPushButton* pause = buttonWithText(window, "Pause")) {
    pause->click();
    QApplication::processEvents();
  }
}

TEST(MainWindowTest, AsyncSeekDiscardsStaleResults) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 5);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  // Issue two releases before the first result can be processed.
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(5);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));

  QTRY_VERIFY_WITH_TIMEOUT(
      label->text() == "Frame: 6 / 10" && !indicator->isVisible(), 5000);

  const QString perf_text = log->toPlainText();
  EXPECT_TRUE(perf_text.contains("frame=5 total=")) << perf_text.toStdString();
  EXPECT_FALSE(perf_text.contains("frame=2 total=")) << perf_text.toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, AsyncSeekKeepsCurrentImageUntilExact) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 8);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  QLabel* video = videoLabel(window);
  ASSERT_NE(video, nullptr);

  const QImage before = video->pixmap().toImage();
  ASSERT_FALSE(before.isNull());

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(8);

  // While dragging: only the label/overlay change, the image does not.
  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();
  EXPECT_EQ(video->pixmap().toImage(), before);

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));

  // The async result is queued, not applied synchronously; the image must
  // still be unchanged immediately after release.
  EXPECT_TRUE(indicator->isVisible());
  EXPECT_TRUE(label->text().contains("decoding"))
      << label->text().toStdString();
  // No approximate preview: keep showing the current frame until the exact
  // target has been decoded.
  EXPECT_EQ(video->pixmap().toImage(), before);

  QTRY_VERIFY_WITH_TIMEOUT(
      label->text() == "Frame: 9 / 10" && !indicator->isVisible(), 5000);
  EXPECT_NE(video->pixmap().toImage(), before);
}

TEST(MainWindowTest, AsyncSeekCanceledByStop) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 5);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(5);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  EXPECT_TRUE(indicator->isVisible());

  QPushButton* stop = buttonWithText(window, "Stop");
  ASSERT_NE(stop, nullptr);
  stop->click();
  QApplication::processEvents();

  EXPECT_FALSE(indicator->isVisible());
  EXPECT_EQ(label->text(), "Frame: 1 / 10");

  // Let the in-flight result arrive; it must be discarded.
  QTest::qWait(100);
  EXPECT_EQ(label->text(), "Frame: 1 / 10");
  EXPECT_FALSE(log->toPlainText().contains("frame=5 total="))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, AsyncSeekOnRawStream) {
  if (!exists(data_path("output.h264"))) {
    GTEST_SKIP() << "H.264 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("output.h264"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 3);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  const int total = slider->maximum() + 1;
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(3);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));

  QTRY_VERIFY_WITH_TIMEOUT(
      label->text() == QString("Frame: 4 / %1").arg(total) &&
          !indicator->isVisible(),
      5000);
  EXPECT_TRUE(log->toPlainText().contains("async"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, AsyncSeekUpdatesAudioOnExactFrame) {
  if (!exists(data_path("sample_av.mp4"))) {
    GTEST_SKIP() << "audio fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_av.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* audio = window.findChild<AudioPlayer*>();
  ASSERT_NE(audio, nullptr);
  ASSERT_TRUE(audio->HasAudio());
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  const int total = slider->maximum() + 1;

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));

  // The pending seek must not move audio; only the exact frame does. No event
  // loop runs between the release and this assertion, so the queued exact
  // frame cannot have been applied yet.
  EXPECT_EQ(audio->SeekPositionSec(), 0.0);
  QTRY_VERIFY_WITH_TIMEOUT(
      label->text() == QString("Frame: 3 / %1").arg(total) &&
          !indicator->isVisible(),
      5000);
  EXPECT_GT(audio->SeekPositionSec(), 0.0);
}

TEST(MainWindowTest, CancelledAsyncSeekResyncsOnPlay) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 8);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  QLabel* video = videoLabel(window);
  ASSERT_NE(video, nullptr);

  // Capture the exact image of frame 2.
  slider->setValue(2);
  QApplication::processEvents();
  const QImage expected = video->pixmap().toImage();
  ASSERT_FALSE(expected.isNull());

  // Reload to clear the cache and display frame 1 by decoding it. The decoder
  // is now positioned after frame 1 and decoder_stale_ is false.
  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();
  slider->setValue(1);
  QApplication::processEvents();
  log->clear();

  QComboBox* speed = nullptr;
  for (QComboBox* combo : window.findChildren<QComboBox*>()) {
    if (combo->findText("0.25x") >= 0) {
      speed = combo;
      break;
    }
  }
  ASSERT_NE(speed, nullptr);
  speed->setCurrentIndex(speed->findText("0.25x"));

  // Start an async seek, then press Play before the result arrives.
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(8);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  EXPECT_TRUE(indicator->isVisible());

  QPushButton* play = buttonWithText(window, "Play");
  ASSERT_NE(play, nullptr);
  play->click();

  QTRY_VERIFY_WITH_TIMEOUT(label->text() == "Frame: 3 / 10", 5000);
  if (QPushButton* pause = buttonWithText(window, "Pause")) {
    pause->click();
    QApplication::processEvents();
  }

  EXPECT_EQ(video->pixmap().toImage(), expected);
  EXPECT_TRUE(log->toPlainText().contains("resync"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, StepAccumulatesPendingTarget) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 7);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(5);
  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));

  // Both steps are relative to the pending target (5 -> 6 -> 7), not to the
  // still-displayed frame 0.
  QTest::keyClick(&window, Qt::Key_Right);
  QTest::keyClick(&window, Qt::Key_Right);

  EXPECT_TRUE(label->text().contains("Frame: 8 / 10"))
      << label->text().toStdString();
  QTRY_VERIFY_WITH_TIMEOUT(
      label->text() == "Frame: 8 / 10" && !indicator->isVisible(), 5000);

  const QString perf_text = log->toPlainText();
  EXPECT_TRUE(perf_text.contains("frame=7 total=")) << perf_text.toStdString();
  EXPECT_FALSE(perf_text.contains("frame=5 total=")) << perf_text.toStdString();
  EXPECT_FALSE(perf_text.contains("frame=6 total=")) << perf_text.toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, CachedFrameDuringDragSkipsDecode) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);

  slider->setValue(2);  // decode and cache frame 2
  QApplication::processEvents();
  slider->setValue(0);  // back to cached frame 0
  QApplication::processEvents();
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);  // cache hit during drag

  EXPECT_FALSE(indicator->isVisible());
  EXPECT_EQ(label->text(), "Frame: 3 / 10");

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderReleased"));
  QApplication::processEvents();

  EXPECT_TRUE(log->toPlainText().contains("cache"))
      << log->toPlainText().toStdString();
  EXPECT_FALSE(log->toPlainText().contains("seek="))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, StopCancelsPendingDragSeek) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);
  EXPECT_TRUE(indicator->isVisible());

  // Clicking Stop moves focus off the slider first; that must cancel the
  // pending seek instead of decoding before the button handler runs.
  QFocusEvent focus_out(QEvent::FocusOut);
  QApplication::sendEvent(slider, &focus_out);
  QPushButton* stop = buttonWithText(window, "Stop");
  ASSERT_NE(stop, nullptr);
  stop->click();
  QApplication::processEvents();

  EXPECT_FALSE(indicator->isVisible());
  EXPECT_EQ(label->text(), "Frame: 1 / 10");
  EXPECT_FALSE(log->toPlainText().contains("frame=2"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}

TEST(MainWindowTest, FocusLossCancelsPendingDragSeek) {
  if (!exists(data_path("sample_720p.mp4"))) {
    GTEST_SKIP() << "MP4 fixture missing";
  }

  QSettings().setValue("progressMode", 0);
  MainWindow window;
  window.show();
  QApplication::processEvents();
  enablePerfLog(window);

  ASSERT_TRUE(
      window.LoadFile(QString::fromStdString(data_path("sample_720p.mp4"))));
  QApplication::processEvents();

  auto* slider = window.findChild<QSlider*>();
  ASSERT_NE(slider, nullptr);
  ASSERT_GE(slider->maximum(), 2);
  auto* log = window.findChild<QPlainTextEdit*>("perfLog");
  ASSERT_NE(log, nullptr);
  auto* indicator = window.findChild<QLabel*>("decodeIndicator");
  ASSERT_NE(indicator, nullptr);
  QLabel* label = frameLabel(window);
  ASSERT_NE(label, nullptr);
  log->clear();

  ASSERT_TRUE(QMetaObject::invokeMethod(slider, "sliderPressed"));
  slider->setValue(2);
  QFocusEvent focus_out(QEvent::FocusOut);
  QApplication::sendEvent(slider, &focus_out);
  QApplication::processEvents();

  EXPECT_FALSE(indicator->isVisible());
  EXPECT_EQ(label->text(), "Frame: 1 / 10");
  EXPECT_FALSE(log->toPlainText().contains("frame=2"))
      << log->toPlainText().toStdString();

  QSettings().setValue("perfLogVisible", false);
}
