// SPDX-License-Identifier: GPL-2.0-or-later
#include "qpwgraph_pipewire.h"
#include <QtWidgets>
#include <cmath>
#include <functional>
#include <pulse/pulseaudio.h>

namespace {
constexpr int MixerColumnWidth = 220;

QIcon drawSpeakerIcon(bool muted) {
  QPixmap pix(20, 20);
  pix.fill(Qt::transparent);
  QPainter p(&pix);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(QColor("#e5e8f4"), 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  QPainterPath body;
  body.moveTo(3, 8); body.lineTo(7, 8); body.lineTo(12, 4);
  body.lineTo(12, 16); body.lineTo(7, 12); body.lineTo(3, 12); body.closeSubpath();
  p.drawPath(body);
  if (muted) {
    p.drawLine(15, 8, 19, 12); p.drawLine(19, 8, 15, 12);
  } else {
    p.drawArc(QRectF(9, 6, 8, 8), -60 * 16, 120 * 16);
    p.drawArc(QRectF(7, 3, 13, 14), -55 * 16, 110 * 16);
  }
  return QIcon(pix);
}
QIcon speakerIcon(bool muted) {
  static const QIcon on = drawSpeakerIcon(false);
  static const QIcon off = drawSpeakerIcon(true);
  return muted ? off : on;
}
void submit(pa_operation *op) {
  if (op)
    pa_operation_unref(op);
}

// Audio clients often provide only application.name. Resolve that name through
// desktop entries before falling back to a generic icon.
QStringList desktopDataRoots() {
  QStringList roots = QStandardPaths::standardLocations(QStandardPaths::GenericDataLocation);
  roots << QDir::homePath() + "/.local/share"
        << QDir::homePath() + "/.local/share/flatpak/exports/share"
        << "/var/lib/flatpak/exports/share"
        << "/run/host/share" << "/run/host/usr/share";
  roots.removeDuplicates();
  return roots;
}

// Match versioned executables and wrapper names against installed desktop entries.
QString desktopMatchName(QString name) {
  name = QFileInfo(name.trimmed()).fileName().toCaseFolded();
  if (name.endsWith(".desktop")) name.chop(8);
  if (name.endsWith(".appimage")) name.chop(9);
  static const QRegularExpression version(
      R"((?:[-_ .]v?\d+(?:[._-]\d+)*)(?:[-_](?:x86_64|aarch64|amd64|arm64|i386))?$)");
  name.remove(version);
  return name.trimmed();
}

QString desktopIconFor(const QStringList &names) {
  struct DesktopIndex {
    QHash<QString, QString> ids, classes, labels, binaries, aliases;
    DesktopIndex() {
      for (const auto &root : desktopDataRoots()) {
        QDir dir(root + "/applications");
        const auto files = dir.entryList({"*.desktop"}, QDir::Files, QDir::Name);
        for (const auto &file : files) {
          QFile f(dir.filePath(file));
          if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
          QString icon, label, wm, exec;
          bool section = false;
          while (!f.atEnd()) {
            const QString line = QString::fromUtf8(f.readLine()).trimmed();
            if (line.startsWith('[')) {
              if (section) break;
              section = line == "[Desktop Entry]";
              continue;
            }
            if (!section) continue;
            if (line.startsWith("Icon=")) icon = line.mid(5);
            else if (line.startsWith("Name=")) label = line.mid(5);
            else if (line.startsWith("StartupWMClass=")) wm = line.mid(15);
            else if (line.startsWith("Exec=")) exec = line.mid(5);
          }
          if (icon.isEmpty()) continue;
          auto insert = [&icon, this](QHash<QString, QString> &map, QString key) {
            key = key.trimmed().toCaseFolded();
            if (!key.isEmpty() && !map.contains(key)) map.insert(key, icon);
            const QString alias = desktopMatchName(key);
            if (!alias.isEmpty() && !aliases.contains(alias)) aliases.insert(alias, icon);
          };
          insert(ids, file.chopped(8));
          insert(classes, wm);
          insert(labels, label);
          const auto args = QProcess::splitCommand(exec);
          int command = 0;
          if (!args.isEmpty() && QFileInfo(args.first()).fileName() == "env") {
            ++command;
            while (command < args.size() &&
                   (args[command].startsWith('-') || args[command].contains('='))) ++command;
          }
          if (command < args.size()) insert(binaries, QFileInfo(args[command]).fileName());
        }
      }
    }
  };
  static const DesktopIndex index;
  QStringList candidates;
  static const QRegularExpression brackets(R"(\[([^\[\]]+)\])");
  for (const auto &name : names) {
    candidates << name;
    auto match = brackets.match(name);
    if (match.hasMatch()) candidates << match.captured(1);
  }
  for (auto name : candidates) {
    name = QFileInfo(name.trimmed()).fileName().toCaseFolded();
    if (name.endsWith(".desktop")) name.chop(8);
    if (name.isEmpty()) continue;
    for (const auto *map : {&index.ids, &index.classes, &index.labels, &index.binaries})
      if (map->contains(name)) return map->value(name);
  }
  for (const auto &name : candidates) {
    const QString alias = desktopMatchName(name);
    if (!alias.isEmpty() && index.aliases.contains(alias)) return index.aliases.value(alias);
  }
  return {};
}

QIcon resolveIconFile(const QString &name) {
  if (name.isEmpty()) return {};
  auto valid = [](const QIcon &icon) { return !icon.isNull() && !icon.pixmap(20, 20).isNull(); };
  if (QFileInfo(name).isAbsolute()) {
    QIcon icon(name);
    return valid(icon) ? icon : QIcon();
  }
  QIcon themed = QIcon::fromTheme(name);
  if (valid(themed)) return themed;

  // Some portable builds and sandboxed Qt platforms have no icon theme engine.
  QStringList themes = {QIcon::themeName(), QIcon::fallbackThemeName()};
  QSettings kde(QDir::homePath() + "/.config/kdeglobals", QSettings::IniFormat);
  themes << kde.value("Icons/Theme").toString() << "breeze" << "Adwaita" << "hicolor";
  themes.removeAll(QString());
  themes.removeDuplicates();
  QStringList roots = {QDir::homePath() + "/.icons"};
  for (const auto &root : desktopDataRoots()) roots << root + "/icons";
  const QStringList extensions = {".png", ".svg", ".svgz", ".xpm"};
  for (const auto &theme : themes) {
    for (const auto &root : roots) {
      QDir dir(root + "/" + theme);
      if (!dir.exists()) continue;
      const auto sizes = dir.entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name);
      for (const auto &size : sizes) {
        QDir sizeDir(dir.filePath(size));
        for (const auto &category : {"apps", "applications", "status", "actions", "devices", "places"}) {
          for (const auto &ext : extensions) {
            const QString path = sizeDir.filePath(QString(category) + "/" + name + ext);
            if (QFileInfo::exists(path)) {
              QIcon icon(path);
              if (valid(icon)) return icon;
            }
          }
        }
      }
    }
  }
  for (const auto &root : desktopDataRoots())
    for (const auto &ext : extensions) {
      const QString path = root + "/pixmaps/" + name + ext;
      if (QFileInfo::exists(path)) {
        QIcon icon(path);
        if (valid(icon)) return icon;
      }
    }
  return {};
}

QIcon applicationIcon(const QString &advertised, const QString &appId,
                      const QString &binary, const QString &name) {
  const QStringList candidates = {advertised, appId, QFileInfo(binary).fileName(), name};
  static QHash<QString, QIcon> cache;
  const QString cacheKey = candidates.join(QChar(0x1f));
  if (cache.contains(cacheKey)) return cache.value(cacheKey);
  QIcon icon = resolveIconFile(advertised);
  if (icon.isNull()) icon = resolveIconFile(desktopIconFor(candidates));
  if (icon.isNull()) {
    for (const auto &candidate : candidates) {
      if (candidate.isEmpty()) continue;
      QString key = candidate;
      if (key.endsWith(".desktop", Qt::CaseInsensitive)) key.chop(8);
      icon = resolveIconFile(key);
      if (icon.isNull()) icon = resolveIconFile(key.toLower());
      if (!icon.isNull()) break;
    }
  }
  if (icon.isNull()) icon = resolveIconFile("audio-x-generic");
  if (icon.isNull()) icon = QApplication::style()->standardIcon(QStyle::SP_ComputerIcon);
  cache.insert(cacheKey, icon);
  return icon;
}

QIcon mosaicIcon(const QList<QIcon> &icons) {
  if (icons.isEmpty()) return QIcon::fromTheme("folder", QApplication::style()->standardIcon(QStyle::SP_DirIcon));
  if (icons.size() == 1) return icons.first();
  QPixmap pix(24, 24);
  pix.fill(Qt::transparent);
  QPainter painter(&pix);
  const int count = qMin(4, int(icons.size()));
  for (int i = 0; i < count; ++i) {
    const int size = count == 2 ? 11 : 10;
    const int x = (i % 2) * 12 + 1;
    const int y = count == 2 ? 6 : (i / 2) * 12 + 1;
    icons[i].paint(&painter, QRect(x, y, size, size));
  }
  return QIcon(pix);
}

bool isEasyEffects(const QString &name) {
  return name.contains("easyeffects", Qt::CaseInsensitive) ||
         name.contains("easy effects", Qt::CaseInsensitive) ||
         name.contains("ee_", Qt::CaseInsensitive);
}
QIcon microphoneIcon() {
  QPixmap pix(24, 24);
  pix.fill(Qt::transparent);
  QPainter p(&pix);
  p.setRenderHint(QPainter::Antialiasing);
  p.setPen(QPen(QColor("#e5e8f4"), 1.7, Qt::SolidLine, Qt::RoundCap));
  p.setBrush(QColor("#e5e8f4"));
  p.drawRoundedRect(QRectF(9, 3, 6, 12), 3, 3);
  p.setBrush(Qt::NoBrush);
  p.drawArc(QRectF(6, 8, 12, 11), 180 * 16, 180 * 16);
  p.drawLine(12, 19, 12, 22);
  p.drawLine(9, 22, 15, 22);
  return QIcon(pix);
}
QIcon groupHeaderIcon(const QIcon &icon) {
  QPixmap pix(48, 24);
  pix.fill(Qt::transparent);
  QPainter p(&pix);
  p.setRenderHint(QPainter::Antialiasing);
  QPainterPath folder;
  folder.moveTo(2, 6);
  folder.lineTo(9, 6); folder.lineTo(12, 9); folder.lineTo(21, 9);
  folder.lineTo(21, 19); folder.lineTo(2, 19); folder.closeSubpath();
  p.setPen(QPen(QColor("#ffffff"), 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
  p.setBrush(QColor(255, 255, 255, 30));
  p.drawPath(folder);
  icon.paint(&p, QRect(25, 1, 23, 23));
  return QIcon(pix);
}

struct ChannelTitle : QLabel {
  QString fullName;
  void updateText() {
    setText(fontMetrics().elidedText(fullName, Qt::ElideRight, width()));
  }
  void setName(const QString &name) {
    if (fullName == name) return;
    fullName = name;
    setToolTip(name);
    updateText();
  }
  void resizeEvent(QResizeEvent *event) override {
    QLabel::resizeEvent(event);
    updateText();
  }
};

struct Channel : QFrame {
  pa_context *context;
  uint32_t id;
  bool output;
  bool capture = false;
  bool recording = false;
  bool filter = false;
  bool easyEffects = false;
  bool defaultAlias = false;
  QString systemName;
  QString profile, appKey;
  QIcon appIcon;
  QLabel *appBadge = nullptr;
  QSet<uint32_t> restored;

  pa_cvolume volume{};
  pa_stream *meter = nullptr;
  QString device;
  ChannelTitle *title = new ChannelTitle;
  QLabel *value = new QLabel;
  QString originalName, virtualName;
  uint32_t ownerModule = PA_INVALID_INDEX;
  std::function<void(Channel *, QPoint)> menuRequested;
  QPushButton *mute = new QPushButton(QCoreApplication::translate("WaveMixer", "Mute"));
  QProgressBar *peak = new QProgressBar;
  QSlider *gain;
  QElapsedTimer pending;
  QElapsedTimer meterRetry;
  QElapsedTimer discovered;
  float level = 0;
  int groupGain = 100;

  Channel(pa_context *c, uint32_t index, bool sink, QString color)
      : context(c), id(index), output(sink) {
    discovered.start();
    setObjectName("strip");
    auto box = new QVBoxLayout(this);
    box->setContentsMargins(11, 7, 11, 7);
    box->setSpacing(4);
    setFixedWidth(MixerColumnWidth);
    title->setTextFormat(Qt::PlainText);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title->setStyleSheet("font-weight:600;color:" + color);
    if (output) box->addWidget(title);
    else {
      auto heading = new QHBoxLayout;
      heading->setSpacing(6);
      appBadge = new QLabel;
      appBadge->setFixedSize(20, 20);
      heading->addWidget(appBadge);
      heading->addWidget(title, 1);
      box->addLayout(heading);
    }
    gain = new QSlider(Qt::Horizontal);
    gain->setRange(0, 100);
    gain->setMinimumWidth(42);
    auto row = new QHBoxLayout;
    mute->setCheckable(true);
    mute->setText({});
    mute->setIcon(speakerIcon(false));
    mute->setFixedSize(26, 21);
    mute->setToolTip(QCoreApplication::translate("WaveMixer", "Mute"));
    row->addWidget(mute);
    row->addWidget(gain, 1);
    value->setFixedWidth(40);
    value->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row->addWidget(value);
    box->addLayout(row);
    peak->setTextVisible(false);
    peak->setFixedHeight(3);
    peak->setRange(0, 100);
    peak->setValue(0);
    box->addWidget(peak);
    connect(gain, &QSlider::valueChanged, this, [this](int v) { applyGain(v); });
    connect(mute, &QPushButton::clicked, this, [this](bool on) { setMuted(on); });
    for (auto child : findChildren<QWidget *>()) child->installEventFilter(this);
  }
  void applyGain(int v) {
    pending.start();
    value->setText(QString::number(v) + "%");
    if (defaultAlias) return;
    const auto effective = pa_volume_t(qint64(v) * groupGain * PA_VOLUME_NORM / 10000);
    pa_cvolume_scale(&volume, effective);
    submit(recording ? pa_context_set_source_output_volume(context, id, &volume, nullptr, nullptr)
         : capture ? pa_context_set_source_volume_by_index(context, id, &volume, nullptr, nullptr)
         : output ? pa_context_set_sink_volume_by_index(context, id, &volume, nullptr, nullptr)
                  : pa_context_set_sink_input_volume(context, id, &volume, nullptr, nullptr));
  }
  void setGroupGain(int factor, int base) {
    factor = qBound(0, factor, 100);
    base = qBound(0, base, 100);
    if (groupGain == factor && gain->value() == base) return;
    groupGain = factor;
    {
      QSignalBlocker block(gain);
      gain->setValue(base);
    }
    applyGain(base);
  }
  bool setAppIcon(const QIcon &icon) {
    if (!appBadge || appIcon.cacheKey() == icon.cacheKey()) return false;
    appIcon = icon;
    appBadge->setPixmap(icon.pixmap(20, 20));
    return true;
  }
  void setGrouped(bool grouped) {
    auto box = qobject_cast<QVBoxLayout *>(layout());
    if (box) box->setContentsMargins(grouped ? 23 : 11, 7, 11, 7);
    if (property("grouped").toBool() != grouped) {
      setProperty("grouped", grouped);
      style()->unpolish(this);
      style()->polish(this);
    }
  }
  void setMuted(bool on) {
    pending.start();
    mute->setChecked(on);
    mute->setIcon(speakerIcon(on));
    mute->setToolTip(on ? QCoreApplication::translate("WaveMixer", "Unmute") : QCoreApplication::translate("WaveMixer", "Mute"));
    if (defaultAlias) return;
    submit(recording ? pa_context_set_source_output_mute(context, id, on, nullptr, nullptr)
         : capture ? pa_context_set_source_mute_by_index(context, id, on, nullptr, nullptr)
         : output ? pa_context_set_sink_mute_by_index(context, id, on, nullptr, nullptr)
                  : pa_context_set_sink_input_mute(context, id, on, nullptr, nullptr));
  }
  bool eventFilter(QObject *obj, QEvent *event) override {
    if (event->type() == QEvent::ContextMenu && menuRequested) {
      menuRequested(this, static_cast<QContextMenuEvent *>(event)->globalPos());
      return true;
    }
    return QFrame::eventFilter(obj, event);
  }
  void contextMenuEvent(QContextMenuEvent *event) override {
    if (menuRequested) menuRequested(this, event->globalPos());
    event->accept();
  }
  ~Channel() override { stopMeter(); }
  void stopMeter() {
    if (meter) {
      pa_stream_set_read_callback(meter, nullptr, nullptr);
      pa_stream_disconnect(meter);
      pa_stream_unref(meter);
      meter = nullptr;
    }
  }
  void monitor(QString name) {
    if (easyEffects || isEasyEffects(name)) {
      stopMeter();
      device.clear();
      return;
    }
    if (device == name && meter &&
        PA_STREAM_IS_GOOD(pa_stream_get_state(meter)))
      return;
    if (device == name && meterRetry.isValid() && meterRetry.elapsed() < 500)
      return;
    stopMeter();
    device = name;
    meterRetry.start();
    if (name.isEmpty())
      return;
    pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, 30, 1};
    meter = pa_stream_new(context, "Wave peak", &spec, nullptr);
    if (!meter)
      return;
    if (!output && !capture && pa_stream_set_monitor_stream(meter, id) < 0) {
      stopMeter();
      return;
    }
    pa_stream_set_read_callback(
        meter,
        [](pa_stream *s, size_t, void *data) {
          const void *buf = nullptr;
          size_t n = 0;
          if (pa_stream_peek(s, &buf, &n) < 0 || !n)
            return;
          auto self = static_cast<Channel *>(data);
          if (buf)
            for (size_t i = 0; i < n / sizeof(float); ++i)
              self->level = qMax(self->level,
                  std::abs(static_cast<const float *>(buf)[i]));
          pa_stream_drop(s);
        },
        this);
    pa_buffer_attr attr{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
                        sizeof(float)};
    if (pa_stream_connect_record(meter, name.toUtf8(), &attr,
                             pa_stream_flags_t(PA_STREAM_PEAK_DETECT |
                                               PA_STREAM_DONT_MOVE |
                                               PA_STREAM_DONT_INHIBIT_AUTO_SUSPEND |
                                               PA_STREAM_ADJUST_LATENCY)) < 0)
      stopMeter();
  }
  void sync(QString name, const pa_cvolume &vol, bool muted) {
    originalName = name;
    displayName(title->property("alias").toString());
    if (gain->isSliderDown() || (pending.isValid() && pending.elapsed() < 350))
      return;
    volume = vol;
    int v = groupGain == 100 ? qRound(pa_cvolume_max(&vol) * 100.0 / PA_VOLUME_NORM)
                             : gain->value();
    QSignalBlocker block(gain);
    gain->setValue(v);
    value->setText(QString::number(v) + "%");
    mute->setChecked(muted);
    mute->setIcon(speakerIcon(muted));
    mute->setToolTip(muted ? QCoreApplication::translate("WaveMixer", "Unmute") : QCoreApplication::translate("WaveMixer", "Mute"));
  }
  void displayName(const QString &alias) {
    title->setProperty("alias", alias);
    const QString name = alias.isEmpty() ? originalName : alias;
    title->setName(name);
  }
};

struct Send : QFrame {
  QPushButton *toggle = new QPushButton;
  QPushButton *mute = new QPushButton;
  QSlider *gain = new QSlider(Qt::Horizontal);
  QLabel *value = new QLabel;
  Send() {
    setObjectName("cell");
    setFixedWidth(MixerColumnWidth);
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 6, 10, 6);
    layout->setSpacing(4);
    auto top = new QHBoxLayout;
    toggle->setObjectName("send");
    toggle->setCheckable(true);
    toggle->setCursor(Qt::PointingHandCursor);
    toggle->setMinimumWidth(75);
    top->addWidget(toggle);
    mute->setObjectName("routeMute");
    mute->setCheckable(true);
    mute->setFixedSize(26, 22);
    top->addWidget(mute);
    top->addStretch();
    top->addWidget(value);
    layout->addLayout(top);
    gain->setRange(0, 100);
    gain->setMinimumHeight(18);
    layout->addWidget(gain);
    connect(gain, &QSlider::valueChanged, this,
            [this](int v) { value->setText(QString::number(v) + "%"); });
  }
  void setEmpty(bool empty) {
    if (property("empty").toBool() == empty) return;
    setProperty("empty", empty);
    for (QWidget *child : {static_cast<QWidget *>(toggle), static_cast<QWidget *>(mute),
                           static_cast<QWidget *>(gain), static_cast<QWidget *>(value)})
      child->setVisible(!empty);
    style()->unpolish(this);
    style()->polish(this);
  }
  void sync(qpwgraph_pipewire::Route state, int volume, bool muted = false) {
    if (property("empty").toBool()) return;
    const bool active = state == qpwgraph_pipewire::On;
    toggle->setEnabled(state != qpwgraph_pipewire::Unavailable);
    toggle->setChecked(active);
    toggle->setText(active                                ? QCoreApplication::translate("WaveMixer", "✓  Linked")
                    : state == qpwgraph_pipewire::Partial ? QCoreApplication::translate("WaveMixer", "Complete")
                    : toggle->isEnabled()                 ? QCoreApplication::translate("WaveMixer", "+  Add")
                                                          : "—");
    toggle->ensurePolished();
    toggle->setMinimumWidth(qMax(75, toggle->sizeHint().width() + 4));
    mute->setEnabled(active);
    mute->setChecked(active && muted);
    mute->setIcon(speakerIcon(active && muted));
    mute->setToolTip(muted ? QCoreApplication::translate("WaveMixer", "Unmute this route") : QCoreApplication::translate("WaveMixer", "Mute this route"));
    if (property("muted").toBool() != (active && muted)) {
      setProperty("muted", active && muted);
      style()->unpolish(this);
      style()->polish(this);
    }
    gain->setEnabled(active && !muted);
    if (!gain->isSliderDown()) {
      QSignalBlocker block(gain);
      gain->setValue(active ? volume : 0);
      value->setText(active ? QString::number(qBound(0, volume, 100)) + "%" : "");
    }
  }
};

class Mixer : public QWidget {
  pa_mainloop *loop = pa_mainloop_new();
  pa_context *ctx = nullptr;
  QMap<uint32_t, Channel *> outputs, inputs;
  QSet<uint32_t> seen;
  qpwgraph_pipewire *pw;
  QGridLayout *grid = new QGridLayout;
  QScrollArea *scrollArea = nullptr;
  double horizontalRemainder = 0;

  uint sourceId(uint id) const { return id == DefaultInput ? defaultInputId : id; }
  uint sinkId(uint id) const { return id == DefaultOutput ? defaultOutputId : id; }
  qpwgraph_pipewire::Route routeState(uint in, uint out, int change = -1) {
    return pw->audioRoute(sourceId(in), sinkId(out), change);
  }
  int routeLevel(uint in, uint out) { return pw->routeVolume(sourceId(in), sinkId(out)); }
  bool routeSetLevel(uint in, uint out, int level) {
    return pw->setRouteVolume(sourceId(in), sinkId(out), level);
  }
  static void serverInfo(pa_context *, const pa_server_info *info, void *data) {
    if (!info) return;
    auto m = static_cast<Mixer *>(data);
    m->defaultInputName = QString::fromUtf8(info->default_source_name);
    m->defaultOutputName = QString::fromUtf8(info->default_sink_name);
  }
  void syncDefaults() {
    uint inId = 0, outId = 0;
    for (auto ch : inputs)
      if (!ch->defaultAlias && ch->capture && ch->systemName == defaultInputName) inId = ch->id;
    for (auto ch : outputs)
      if (!ch->defaultAlias && !ch->recording && !ch->filter && ch->systemName == defaultOutputName) outId = ch->id;
    if (inId != defaultInputId || outId != defaultOutputId) {
      // Remove only routes managed through the previous default alias.
      for (auto in : inputs) for (auto out : outputs) {
        if (!(in->id == DefaultInput && inId != defaultInputId) &&
            !(out->id == DefaultOutput && outId != defaultOutputId)) continue;
        if (mix.value(routeKey({in->id, out->id}), -1).toInt() >= 0 &&
            sourceId(in->id) && sinkId(out->id)) {
          pw->audioRoute(sourceId(in->id), sinkId(out->id), 0);
          if (inputs.contains(sourceId(in->id)) && outputs.contains(sinkId(out->id)))
            mix.setValue(routeKey({sourceId(in->id), sinkId(out->id)}), -1);
        }
        in->restored.remove(out->id);
      }
      defaultInputId = inId;
      defaultOutputId = outId;
      dirty = true;
    }
    auto alias = [this](uint id, bool output, const QString &label) {
      auto &map = output ? outputs : inputs;
      if (map.contains(id)) return;
      auto ch = get(id, output);
      ch->defaultAlias = true;
      ch->profile = (output ? "output-" : "input-") + keyFor({"system-default"});
      ch->originalName = label;
      ch->displayName({});
      ch->gain->setEnabled(false);
      ch->mute->setEnabled(false);
      if (!output) ch->setAppIcon(microphoneIcon());
      connect(ch->gain, &QSlider::valueChanged, this, [this, output](int v) {
        auto physical = output ? outputs.value(defaultOutputId) : inputs.value(defaultInputId);
        if (physical && physical->gain->isEnabled()) physical->gain->setValue(v);
      });
      connect(ch->mute, &QPushButton::clicked, this, [this, output](bool on) {
        auto physical = output ? outputs.value(defaultOutputId) : inputs.value(defaultInputId);
        if (physical && physical->mute->isEnabled() && physical->mute->isChecked() != on)
          physical->mute->click();
      });
      dirty = true;
    };
    alias(DefaultInput, false, QCoreApplication::translate("WaveMixer", "System default microphone"));
    alias(DefaultOutput, true, QCoreApplication::translate("WaveMixer", "System default output"));
    auto update = [this](QComboBox *box, bool output, const QString &selected) {
      QSignalBlocker block(box);
      box->clear();
      auto &map = output ? outputs : inputs;
      for (auto ch : map) {
        if (ch->defaultAlias || ch->filter || ch->recording || (!output && !ch->capture)) continue;
        box->addItem(ch->originalName, ch->systemName);
      }
      box->setCurrentIndex(box->findData(selected));
    };
    update(inputSelector, false, defaultInputName);
    update(outputSelector, true, defaultOutputName);
  }
  void syncDefaultControls() {
    auto sync = [](Channel *alias, Channel *physical) {
      if (!alias) return;
      alias->gain->setEnabled(physical && physical->gain->isEnabled());
      alias->mute->setEnabled(physical && physical->mute->isEnabled());
      if (!physical) {
        alias->value->setText("—");
        return;
      }
      alias->sync(alias->originalName, physical->volume, physical->mute->isChecked());
    };
    sync(inputs.value(DefaultInput), inputs.value(defaultInputId));
    sync(outputs.value(DefaultOutput), outputs.value(defaultOutputId));
  }
  void pinInputColumn() {
    if (!scrollArea) return;
    const int x = scrollArea->horizontalScrollBar()->value();
    const int y = scrollArea->verticalScrollBar()->value();
    for (int row = 1; row < grid->rowCount(); ++row) {
      auto item = grid->itemAtPosition(row, 0);
      if (!item || !item->widget()) continue;
      auto widget = item->widget();
      widget->move(x, grid->cellRect(row, 0).y());
      widget->raise();
    }
    for (int col = 1; col < grid->columnCount(); ++col) {
      auto item = grid->itemAtPosition(0, col);
      if (!item || !item->widget()) continue;
      auto widget = item->widget();
      widget->move(grid->cellRect(0, col).x(), y);
      widget->raise();
    }
    if (auto item = grid->itemAtPosition(0, 0); item && item->widget()) {
      item->widget()->move(x, y);
      item->widget()->raise();
    }
  }
  void schedulePin() {
    QTimer::singleShot(0, this, [this] { pinInputColumn(); });
  }
  void watchWheel(QWidget *widget) {
    widget->installEventFilter(this);
    for (auto child : widget->findChildren<QWidget *>())
      child->installEventFilter(this);
  }
  using Pair = QPair<uint, uint>;
  QMap<Pair, Send *> routes;
  using GroupPair = QPair<QString, uint>;
  QMap<QString, QFrame *> groupStrips;
  QMap<QString, QProgressBar *> groupMeters;
  QMap<GroupPair, Send *> groupRoutes;
  static constexpr uint DefaultInput = UINT32_MAX - 1;
  static constexpr uint DefaultOutput = UINT32_MAX - 2;
  uint defaultInputId = 0, defaultOutputId = 0;
  QString defaultInputName, defaultOutputName;
  QComboBox *inputSelector = new QComboBox(this);
  QComboBox *outputSelector = new QComboBox(this);
  QPushButton *masterMute = new QPushButton(this);
  QPushButton *showHidden = new QPushButton(this);
  QPushButton *showEasyEffects = new QPushButton(this);
  QPushButton *hideEmptyGroups = new QPushButton(this);
  // The graph uses transient serials. Only persistent device and application
  // identities belong on disk. Absence of a send differs from a silent send.
  QSettings mix{QSettings::IniFormat, QSettings::UserScope, "wave-mixer", "mix"};
  QSet<QString> claimed;
  bool subscribed = false;
  bool rescan = true;
  QElapsedTimer scanClock, requestClock, graphClock, reconnectClock;
  QElapsedTimer meterClock;
  QElapsedTimer virtualRetry;
  struct VirtualRequest {
    Mixer *mixer;
    QString key, name;
  };
  QSet<VirtualRequest *> virtualRequests;

  static QByteArray virtualArgs(const QString &key, const QString &name) {
    // Names are validated before storage. Quote the property list for Pulse.
    return QString("sink_name=%1 sink_properties=\"device.description='%2'\"")
        .arg(key, name).toUtf8();
  }
  static void virtualCreated(pa_context *, uint32_t index, void *data) {
    auto req = static_cast<VirtualRequest *>(data);
    auto m = req->mixer;
    if (index != PA_INVALID_INDEX) {
      m->mix.setValue("virtuals/" + req->key, req->name);
      m->mix.sync();
      m->rescan = true;
    } else {
      m->status->setText(QCoreApplication::translate("WaveMixer", "Could not create virtual output"));
    }
    m->virtualRequests.remove(req);
    delete req;
  }
  static void virtualRemoved(pa_context *, int success, void *data) {
    auto req = static_cast<VirtualRequest *>(data);
    auto m = req->mixer;
    if (success) {
      m->mix.remove("virtuals/" + req->key);
      m->mix.remove("output-" + keyFor({req->key}));
      m->mix.sync();
      m->rescan = true;
    } else {
      m->status->setText(QCoreApplication::translate("WaveMixer", "Could not remove virtual output"));
    }
    m->virtualRequests.remove(req);
    delete req;
  }
  void createVirtual() {
    if (!ctx || pa_context_get_state(ctx) != PA_CONTEXT_READY) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, QCoreApplication::translate("WaveMixer", "Create virtual output"),
        QCoreApplication::translate("WaveMixer", "Output name"), QLineEdit::Normal, "StreamMix", &ok).trimmed();
    if (!ok) return;
    static const QRegularExpression valid("^[\\p{L}\\p{N} _.-]{1,48}$");
    if (!valid.match(name).hasMatch()) {
      QMessageBox::warning(this, QCoreApplication::translate("WaveMixer", "Invalid name"),
          QCoreApplication::translate("WaveMixer", "Use 1–48 letters, numbers, spaces, dots, underscores or hyphens."));
      return;
    }
    if (!ctx || pa_context_get_state(ctx) != PA_CONTEXT_READY) return;
    const QString key = "wave_mixer_" + QUuid::createUuid().toString(QUuid::Id128);
    auto req = new VirtualRequest{this, key, name};
    virtualRequests.insert(req);
    auto op = pa_context_load_module(ctx, "module-null-sink",
        virtualArgs(key, name).constData(), virtualCreated, req);
    if (!op) {
      virtualRequests.remove(req);
      delete req;
      status->setText(QCoreApplication::translate("WaveMixer", "Could not create virtual output"));
    }
    submit(op);
  }
  void removeVirtual(Channel *ch) {
    if (!ch || ch->ownerModule == PA_INVALID_INDEX || !ctx) return;
    QPointer<Channel> guard(ch);
    const QString key = ch->virtualName;
    const uint32_t module = ch->ownerModule;
    if (QMessageBox::question(this, QCoreApplication::translate("WaveMixer", "Remove virtual output"),
          QCoreApplication::translate("WaveMixer", "Remove this virtual output and its active connections?")) != QMessageBox::Yes)
      return;
    if (!guard || guard->virtualName != key || guard->ownerModule != module ||
        !ctx || pa_context_get_state(ctx) != PA_CONTEXT_READY) return;
    auto req = new VirtualRequest{this, key, {}};
    virtualRequests.insert(req);
    auto op = pa_context_unload_module(ctx, module, virtualRemoved, req);
    if (!op) {
      virtualRequests.remove(req);
      delete req;
      status->setText(QCoreApplication::translate("WaveMixer", "Could not remove virtual output"));
    }
    submit(op);
  }
  void restoreVirtuals() {
    if (virtualRetry.isValid() && virtualRetry.elapsed() < 5000) return;
    virtualRetry.start();
    mix.beginGroup("virtuals");
    const auto keys = mix.childKeys();
    for (const auto &key : keys) {
      bool exists = false;
      for (auto out : outputs) if (out->virtualName == key) exists = true;
      if (!exists) {
        const QString name = mix.value(key).toString();
        submit(pa_context_load_module(ctx, "module-null-sink",
            virtualArgs(key, name).constData(), nullptr, nullptr));
      }
    }
    mix.endGroup();
  }
  void channelMenu(Channel *ch, QPoint pos) {
    QPointer<Channel> guard(ch);
    QMenu menu(this);
    auto rename = menu.addAction(QCoreApplication::translate("WaveMixer", "Rename channel…"));
    QAction *visibility = nullptr;
    if (!ch->output && !ch->profile.isEmpty())
      visibility = menu.addAction(mix.value("hidden/" + ch->profile, false).toBool()
          ? QCoreApplication::translate("WaveMixer", "Show source")
          : QCoreApplication::translate("WaveMixer", "Hide source"));
    QMenu *groups = nullptr;
    QAction *newGroup = nullptr, *ungroup = nullptr;
    QMap<QAction *, QString> assignments;
    if (!ch->output && !ch->filter && !ch->defaultAlias) {
      groups = menu.addMenu(QCoreApplication::translate("WaveMixer", "Move to group"));
      newGroup = groups->addAction(QCoreApplication::translate("WaveMixer", "Create group…"));
      ungroup = groups->addAction(QCoreApplication::translate("WaveMixer", "No group"));
      for (const auto &id : groupIds()) {
        auto action = groups->addAction(groupName(id));
        action->setCheckable(true);
        action->setChecked(groupOf(ch->profile) == id);
        assignments.insert(action, id);
      }
    }
    QAction *remove = nullptr;
    if (!ch->virtualName.isEmpty() && ch->ownerModule != PA_INVALID_INDEX)
      remove = menu.addAction(QCoreApplication::translate("WaveMixer", "Remove virtual output…"));
    menu.addSeparator();
    auto create = menu.addAction(QCoreApplication::translate("WaveMixer", "Create virtual output…"));
    auto selected = menu.exec(pos);
    if (!guard) return;
    if (selected == rename) {
      bool ok = false;
      const QString name = QInputDialog::getText(this, QCoreApplication::translate("WaveMixer", "Rename channel"),
          QCoreApplication::translate("WaveMixer", "Display name (empty restores the original)"), QLineEdit::Normal,
          ch->title->fullName, &ok).trimmed();
      if (ok && guard) {
        mix.setValue(guard->profile + "/alias", name);
        guard->displayName(name);
      }
    } else if (visibility && selected == visibility) {
      const QString key = "hidden/" + ch->profile;
      if (mix.value(key, false).toBool()) mix.remove(key);
      else mix.setValue(key, true);
      scheduleLayout();
    } else if (newGroup && selected == newGroup) createGroup(ch->profile);
    else if (ungroup && selected == ungroup) assignGroup(ch->profile, {});
    else if (assignments.contains(selected)) assignGroup(ch->profile, assignments.value(selected));
    else if (remove && selected == remove) removeVirtual(ch);
    else if (selected == create) createVirtual();
  }
  void backgroundMenu(QPoint pos) {
    QMenu menu(this);
    auto create = menu.addAction(QCoreApplication::translate("WaveMixer", "Create virtual output…"));
    create->setEnabled(ctx && pa_context_get_state(ctx) == PA_CONTEXT_READY);
    if (menu.exec(pos) == create) createVirtual();
  }
  void contextMenuEvent(QContextMenuEvent *event) override {
    backgroundMenu(event->globalPos());
    event->accept();
  }

  static QString startupFile() {
    return QStandardPaths::writableLocation(QStandardPaths::ConfigLocation)
        + "/autostart/su.toshta.wave-mixer.desktop";
  }

  void setStartup(bool enabled, QAction *action) {
    const QString path = startupFile();
    bool ok = false;
    if (enabled) {
      if (QDir().mkpath(QFileInfo(path).absolutePath())) {
        QSaveFile file(path);
        QString exe = QCoreApplication::applicationFilePath();
        exe.replace("\\", "\\\\").replace("\"", "\\\"").replace("`", "\\`").replace("$", "\\$").replace("%", "%%");
        const QByteArray entry = QString("[Desktop Entry]\nType=Application\nName=Wave Mixer\nExec=\"%1\" --minimized\nTerminal=false\n")
                                     .arg(exe).toUtf8();
        ok = file.open(QIODevice::WriteOnly) && file.write(entry) == entry.size() && file.commit();
      }
    } else {
      ok = !QFile::exists(path) || QFile::remove(path);
    }
    if (!ok) {
      QSignalBlocker block(action);
      action->setChecked(!enabled);
      status->setText(QCoreApplication::translate("WaveMixer", "Could not change login startup"));
    }
  }

  static QString keyFor(const QStringList &parts) {
    return QString::fromLatin1(QCryptographicHash::hash(
        QJsonDocument(QJsonArray::fromStringList(parts)).toJson(QJsonDocument::Compact),
        QCryptographicHash::Sha256).toHex());
  }

  void identify(Channel *ch, const QString &key, const pa_cvolume &volume,
                bool muted, bool writable) {
    if (!ch->profile.isEmpty() || key.isEmpty()) return;
    QString profile = key;
    for (int n = 2; claimed.contains(profile); ++n)
      profile = key + "-" + QString::number(n);
    claimed.insert(profile);
    ch->profile = profile;
    dirty = true;
    if (!ch->output && !ch->appKey.isEmpty()) {
      mix.setValue("profileApps/" + profile, ch->appKey);
      const QString existing = groupOf(profile);
      const QString appGroup = mix.value("appGroups/" + ch->appKey).toString();
      if (appGroup.isEmpty() && !existing.isEmpty())
        mix.setValue("appGroups/" + ch->appKey, existing);
      else if (existing.isEmpty() && !appGroup.isEmpty() && !groupName(appGroup).isEmpty())
        assignProfile(profile, appGroup);
    }
    ch->displayName(mix.value(profile + "/alias").toString());
    ch->volume = volume;
    const auto volumeKey = profile + "/volume";
    const auto muteKey = profile + "/mute";
    if (mix.contains(muteKey) && mix.value(muteKey).toBool() != muted)
      ch->setMuted(mix.value(muteKey).toBool());
    else
      mix.setValue(muteKey, muted);
    if (writable && pa_cvolume_valid(&volume)) {
      if (mix.contains(volumeKey)) {
        const int v = mix.value(volumeKey).toInt();
        if (v >= 0 && v <= 100 && v != ch->gain->value()) ch->gain->setValue(v);
      } else {
        mix.setValue(volumeKey, ch->gain->value());
      }
    }
    if (!ch->output) {
      const QString group = groupOf(profile);
      ch->setGroupGain(groupVolume(group), mix.value(volumeKey, ch->gain->value()).toInt());
    }
    connect(ch->gain, &QSlider::valueChanged, ch,
            [this, volumeKey](int v) { mix.setValue(volumeKey, v); });
    connect(ch->mute, &QPushButton::clicked, ch,
            [this, muteKey](bool on) { mix.setValue(muteKey, on); });
    const QString group = groupOf(profile);
    if (!ch->output && groupMuted(group)) {
      const QString snapshot = "groupSnapshots/" + group + "/" + profile;
      if (!mix.contains(snapshot)) mix.setValue(snapshot, muted);
      if (!ch->mute->isChecked()) ch->setMuted(true);
    } else if (ch->output && masterMuted()) {
      const QString snapshot = "masterSnapshots/" + profile;
      if (!mix.contains(snapshot)) mix.setValue(snapshot, muted);
      if (!ch->mute->isChecked()) ch->setMuted(true);
    }
  }

  QString routeKey(const Pair &key) const {
    return inputs[key.first]->profile + "/routes/" + outputs[key.second]->profile;
  }
  QStringList groupIds() {
    mix.beginGroup("groups");
    const auto ids = mix.childKeys();
    mix.endGroup();
    return ids;
  }
  QString groupOf(const QString &profile) const {
    return mix.value("membership/" + profile).toString();
  }
  QString groupName(const QString &id) const {
    return mix.value("groups/" + id).toString();
  }
  int groupVolume(const QString &id) const {
    return id.isEmpty() ? 100 : qBound(0, mix.value("groupVolume/" + id, 100).toInt(), 100);
  }
  void setGroupVolume(const QString &id, int volume) {
    volume = qBound(0, volume, 100);
    mix.setValue("groupVolume/" + id, volume);
    for (auto ch : inputs) if (groupOf(ch->profile) == id)
      ch->setGroupGain(volume, mix.value(ch->profile + "/volume", ch->gain->value()).toInt());
    refreshRoutes();
  }
  bool groupMuted(const QString &id) const {
    return mix.value("groupMuted/" + id, false).toBool();
  }
  void scheduleLayout() {
    dirty = true;
    QTimer::singleShot(0, this, [this] { refreshRoutes(); });
  }
  // Group a whole application so subsequent streams inherit the selection.
  void assignGroup(const QString &profile, const QString &id) {
    const QString app = mix.value("profileApps/" + profile).toString();
    if (app.isEmpty()) { assignProfile(profile, id); return; }
    if (id.isEmpty()) mix.remove("appGroups/" + app);
    else mix.setValue("appGroups/" + app, id);
    mix.beginGroup("profileApps");
    const auto profiles = mix.childKeys();
    mix.endGroup();
    for (const auto &p : profiles)
      if (mix.value("profileApps/" + p).toString() == app) assignProfile(p, id);
    scheduleLayout();
  }
  void assignProfile(const QString &profile, const QString &id) {
    const QString old = groupOf(profile);
    if (old == id) return;
    if (groupMuted(old)) {
      const QString snapshot = "groupSnapshots/" + old + "/" + profile;
      const bool previous = mix.value(snapshot, false).toBool();
      mix.setValue(profile + "/mute", previous);
      for (auto ch : inputs)
        if (ch->profile == profile && ch->mute->isChecked() != previous) ch->setMuted(previous);
      mix.remove(snapshot);
    }
    if (id.isEmpty()) mix.remove("membership/" + profile);
    else mix.setValue("membership/" + profile, id);
    if (!id.isEmpty() && groupMuted(id)) {
      mix.setValue("groupSnapshots/" + id + "/" + profile, mix.value(profile + "/mute", false));
      mix.setValue(profile + "/mute", true);
      for (auto ch : inputs)
        if (ch->profile == profile && !ch->mute->isChecked()) ch->setMuted(true);
    }
    for (auto ch : inputs) if (ch->profile == profile)
      ch->setGroupGain(groupVolume(id), mix.value(profile + "/volume", ch->gain->value()).toInt());
    scheduleLayout();
  }
  void createGroup(QString profile = {}) {
    bool ok = false;
    const QString name = QInputDialog::getText(this, QCoreApplication::translate("WaveMixer", "Create group"), QCoreApplication::translate("WaveMixer", "Group name"),
        QLineEdit::Normal, {}, &ok).trimmed();
    if (!ok || name.isEmpty()) return;
    const QString id = QUuid::createUuid().toString(QUuid::Id128);
    mix.setValue("groups/" + id, name);
    if (!profile.isEmpty()) assignGroup(profile, id);
    else scheduleLayout();
  }
  void setGroupMuted(const QString &id, bool muted) {
    mix.beginGroup("membership");
    const auto profiles = mix.childKeys();
    mix.endGroup();
    for (const auto &profile : profiles) {
      if (groupOf(profile) != id) continue;
      const QString snapshot = "groupSnapshots/" + id + "/" + profile;
      bool target = muted;
      if (muted) mix.setValue(snapshot, mix.value(profile + "/mute", false));
      else target = mix.value(snapshot, false).toBool();
      mix.setValue(profile + "/mute", target);
      for (auto ch : inputs)
        if (ch->profile == profile && ch->mute->isChecked() != target) ch->setMuted(target);
      if (!muted) mix.remove(snapshot);
    }
    mix.setValue("groupMuted/" + id, muted);
    scheduleLayout();
  }
  bool masterMuted() const { return mix.value("master/muted", false).toBool(); }
  void updateMasterButton() {
    const bool muted = masterMuted();
    masterMute->setChecked(muted);
    masterMute->setIcon(speakerIcon(muted));
    masterMute->setToolTip(muted ? QCoreApplication::translate("WaveMixer", "Unmute all outputs") : QCoreApplication::translate("WaveMixer", "Mute all outputs"));
  }
  void setMasterMuted(bool muted) {
    for (const auto &key : mix.allKeys()) {
      if (!key.startsWith("output-") || !key.endsWith("/mute") || key.count('/') != 1) continue;
      const QString profile = key.section('/', 0, 0);
      const QString snapshot = "masterSnapshots/" + profile;
      if (muted) mix.setValue(snapshot, mix.value(key, false));
      const bool target = muted ? true : mix.value(snapshot, false).toBool();
      mix.setValue(key, target);
      for (auto ch : outputs)
        if (ch->profile == profile && ch->mute->isChecked() != target) ch->setMuted(target);
      if (!muted) mix.remove(snapshot);
    }
    mix.setValue("master/muted", muted);
    updateMasterButton();
    scheduleLayout();
  }
  bool saveGroupIcon(const QString &id, const QIcon &icon) {
    const QPixmap pix = icon.pixmap(128, 128);
    if (pix.isNull()) return false;
    const QString dir = QFileInfo(mix.fileName()).absolutePath() + "/group-icons";
    if (!QDir().mkpath(dir)) return false;
    const QString old = mix.value("groupIcons/" + id).toString();
    const QString file = dir + "/" + id + "-" + QUuid::createUuid().toString(QUuid::Id128) + ".png";
    if (!pix.save(file, "PNG")) return false;
    mix.setValue("groupIcons/" + id, file);
    if (!old.isEmpty()) QFile::remove(old);
    return true;
  }
  QIcon groupIcon(const QString &id) const {
    const QString file = mix.value("groupIcons/" + id).toString();
    if (!file.isEmpty()) {
      const QIcon custom(file);
      if (!custom.isNull()) return custom;
    }
    QList<QIcon> icons;
    QSet<QString> seenApps;
    for (auto in : inputs) if (groupOf(in->profile) == id && !seenApps.contains(in->appKey)) {
      seenApps.insert(in->appKey);
      if (!in->appIcon.isNull()) icons.append(in->appIcon);
      if (icons.size() == 4) break;
    }
    return mosaicIcon(icons);
  }
  void groupMenu(const QString &id, QPoint pos) {
    QMenu menu(this);
    auto rename = menu.addAction(QCoreApplication::translate("WaveMixer", "Rename group…"));
    auto icons = menu.addMenu(QCoreApplication::translate("WaveMixer", "Group icon"));
    auto automatic = icons->addAction(QCoreApplication::translate("WaveMixer", "Automatic (source icons)"));
    QMap<QAction *, QString> iconChoices;
    QSet<QString> shown;
    for (auto in : inputs) {
      if (in->appKey.isEmpty() || shown.contains(in->appKey)) continue;
      shown.insert(in->appKey);
      auto action = icons->addAction(in->appIcon, in->originalName);
      iconChoices.insert(action, in->appKey);
    }
    icons->addSeparator();
    auto browse = icons->addAction(QCoreApplication::translate("WaveMixer", "Choose image…"));
    auto remove = menu.addAction(QCoreApplication::translate("WaveMixer", "Remove group…"));
    auto choice = menu.exec(pos);
    if (choice == rename) {
      bool ok = false;
      const auto name = QInputDialog::getText(this, QCoreApplication::translate("WaveMixer", "Rename group"), QCoreApplication::translate("WaveMixer", "Group name"),
          QLineEdit::Normal, groupName(id), &ok).trimmed();
      if (ok && !name.isEmpty()) mix.setValue("groups/" + id, name);
    } else if (choice == automatic) {
      const QString file = mix.value("groupIcons/" + id).toString();
      if (!file.isEmpty()) QFile::remove(file);
      mix.remove("groupIcons/" + id);
    } else if (iconChoices.contains(choice)) {
      // Save the icon itself, so it remains available when the app exits.
      for (auto in : inputs) if (in->appKey == iconChoices.value(choice)) {
        saveGroupIcon(id, in->appIcon);
        break;
      }
    } else if (choice == browse) {
      const QString file = QFileDialog::getOpenFileName(this,
          QCoreApplication::translate("WaveMixer", "Choose group icon"), {},
          QCoreApplication::translate("WaveMixer", "Images (*.png *.svg *.jpg *.jpeg *.webp *.ico)"));
      if (!file.isEmpty() && !saveGroupIcon(id, QIcon(file)))
        QMessageBox::warning(this, QCoreApplication::translate("WaveMixer", "Group icon"),
            QCoreApplication::translate("WaveMixer", "Could not load or save the icon."));
    } else if (choice == remove && QMessageBox::question(this, QCoreApplication::translate("WaveMixer", "Remove group"),
        QCoreApplication::translate("WaveMixer", "Remove this group and keep its channels?")) == QMessageBox::Yes) {
      if (groupMuted(id)) setGroupMuted(id, false);
      mix.beginGroup("membership");
      const auto profiles = mix.childKeys();
      mix.endGroup();
      for (const auto &profile : profiles)
        if (groupOf(profile) == id) assignProfile(profile, {});
      mix.beginGroup("appGroups");
      const auto apps = mix.childKeys();
      mix.endGroup();
      for (const auto &app : apps)
        if (mix.value("appGroups/" + app).toString() == id) mix.remove("appGroups/" + app);
      const QString iconFile = mix.value("groupIcons/" + id).toString();
      if (!iconFile.isEmpty()) QFile::remove(iconFile);
      mix.remove("groupIcons/" + id);
      mix.remove("groups/" + id);
      mix.remove("groupMuted/" + id);
      mix.remove("groupVolume/" + id);
    }
    scheduleLayout();
  }
  bool routeMuted(const Pair &key) const {
    return mix.value(routeKey(key) + "/muted", false).toBool();
  }
  void setRouteMuted(const Pair &key, bool muted) {
    if (!inputs.contains(key.first) || !outputs.contains(key.second)) return;
    const QString path = routeKey(key);
    int level = mix.value(path, routeLevel(key.first, key.second)).toInt();
    if (level < 0) return;
    if (routeSetLevel(key.first, key.second, muted ? 0 : level)) {
      mix.setValue(path, level);
      mix.setValue(path + "/muted", muted);
    }
  }

  void restoreRoutes(Channel *in) {
    using PW = qpwgraph_pipewire;
    // Finish known sends first, so that the original default can be removed
    // without losing the source while another destination is being linked.
    for (bool enabled : {true, false}) {
      for (auto out : outputs) {
        if (in->restored.contains(out->id)) continue;
        const QString path = routeKey({in->id, out->id});
        const bool alias = in->defaultAlias || out->defaultAlias;
        if (alias && !mix.contains(path)) continue;
        if (!alias) {
          const bool covered = (in->id == defaultInputId &&
              mix.value(routeKey({DefaultInput, out->id}), -1).toInt() >= 0) ||
              (out->id == defaultOutputId &&
              mix.value(routeKey({in->id, DefaultOutput}), -1).toInt() >= 0) ||
              (in->id == defaultInputId && out->id == defaultOutputId &&
              mix.value(routeKey({DefaultInput, DefaultOutput}), -1).toInt() >= 0);
          if (covered) { in->restored.insert(out->id); continue; }
        }
        const auto state = routeState(in->id, out->id);
        if (state == PW::Unavailable) continue;
        if (!mix.contains(path)) {
          if (state == PW::Partial) continue;
          // Session managers may link a new stream after publishing its node.
          // Avoid saving an initial, transient absence as a permanent disconnect.
          if (state == PW::Off &&
              (in->discovered.elapsed() < 500 || out->discovered.elapsed() < 500))
            continue;
          mix.setValue(path, state == PW::On ? routeLevel(in->id, out->id) : -1);
        }
        const int level = mix.value(path).toInt();
        if ((level >= 0) != enabled) continue;
        if (enabled) {
          if (state != PW::On && routeState(in->id, out->id, 1) != PW::On)
            continue;
          if (!routeSetLevel(in->id, out->id,
                                  mix.value(path + "/muted", false).toBool() ? 0 : level)) continue;
        } else if (state != PW::Off && routeState(in->id, out->id, 0) != PW::Off)
          continue;
        in->restored.insert(out->id);
      }
    }
  }

  static void changed(pa_context *, pa_subscription_event_type_t event,
                      uint32_t, void *data) {
    auto m = static_cast<Mixer *>(data);
    const auto facility = event & PA_SUBSCRIPTION_EVENT_FACILITY_MASK;
    if (facility == PA_SUBSCRIPTION_EVENT_SINK ||
        facility == PA_SUBSCRIPTION_EVENT_SINK_INPUT ||
        facility == PA_SUBSCRIPTION_EVENT_SOURCE_OUTPUT ||
        facility == PA_SUBSCRIPTION_EVENT_SOURCE ||
        facility == PA_SUBSCRIPTION_EVENT_SERVER)
      m->rescan = true;
  }
  bool effectVisible(Channel *ch) const {
    return !ch->easyEffects || showEasyEffects->isChecked();
  }
  bool sourceVisible(Channel *in) const {
    return effectVisible(in) && (!mix.value("hidden/" + in->profile, false).toBool() || showHidden->isChecked());
  }
  void addInputRow(Channel *in, int row, bool visible) {
    visible = visible && sourceVisible(in);
    const bool hidden = mix.value("hidden/" + in->profile, false).toBool();
    in->setProperty("hiddenSource", hidden);
    in->setToolTip(hidden ? QCoreApplication::translate("WaveMixer", "Hidden source") : QString());
    grid->addWidget(in, row, 0);
    in->setGrouped(!groupOf(in->profile).isEmpty());
    in->setVisible(visible);
    in->mute->setEnabled(!in->filter && !in->defaultAlias && !groupMuted(groupOf(in->profile)));
    int col = 1;
    for (auto out : outputs) {
      Pair key(in->id, out->id);
      auto b = new Send;
      b->setProperty("grouped", !groupOf(in->profile).isEmpty());
      watchWheel(b);
      const auto label = in->title->toolTip() + " → " + out->title->toolTip();
      b->setToolTip(label);
      b->gain->setAccessibleName(label);
      b->toggle->setAccessibleName(label + " link");
      b->mute->setAccessibleName(label);
      connect(b->gain, &QSlider::valueChanged, this, [this, key, b](int v) {
        if (routeSetLevel(key.first, key.second, v)) {
          mix.setValue(routeKey(key), v);
        } else {
          status->setText(QCoreApplication::translate("WaveMixer", "Could not adjust route · check PipeWire Graph"));
          QSignalBlocker block(b->gain);
          const int actual = routeLevel(key.first, key.second);
          b->gain->setValue(actual);
          b->value->setText(QString::number(actual) + "%");
        }
      });
      connect(b->mute, &QPushButton::clicked, this, [this, key](bool on) {
        setRouteMuted(key, on);
        refreshRoutes();
      });
      connect(b->toggle, &QPushButton::clicked, this, [this, key](bool on) {
        auto result = routeState(key.first, key.second, on);
        if (result == (on ? qpwgraph_pipewire::On : qpwgraph_pipewire::Off)) {
          inputs[key.first]->restored.insert(key.second);
          mix.setValue(routeKey(key), on ? 100 : -1);
          mix.remove(routeKey(key) + "/muted");
        } else status->setText(QCoreApplication::translate("WaveMixer", "Route incomplete · check PipeWire Graph"));
        refreshRoutes();
      });
      grid->addWidget(b, row, col++);
      b->setVisible(visible && effectVisible(out));
      routes.insert(key, b);
    }
  }

  QList<Pair> groupMembers(const QString &id, uint out) const {
    QList<Pair> members;
    for (auto in : inputs)
      if (groupOf(in->profile) == id) members.append({in->id, out});
    return members;
  }
  void addGroupRow(const QString &id, int row) {
    auto frame = new QFrame;
    frame->setObjectName("strip");
    frame->setProperty("groupHeader", true);
    frame->setFixedWidth(MixerColumnWidth);
    auto layout = new QVBoxLayout(frame);
    layout->setContentsMargins(11, 7, 11, 7);
    auto top = new QHBoxLayout;
    auto expand = new QPushButton;
    expand->setObjectName("groupExpand");
    const bool expanded = mix.value("expanded/" + id, false).toBool();
    const QString name = groupName(id);
    int count = 0;
    for (auto in : inputs) if (groupOf(in->profile) == id) ++count;
    auto heading = new QHBoxLayout(expand);
    heading->setContentsMargins(3, 1, 3, 1);
    heading->setSpacing(3);
    auto icon = new QLabel;
    icon->setPixmap(groupHeaderIcon(groupIcon(id)).pixmap(48, 24));
    icon->setFixedSize(48, 24);
    auto arrow = new QLabel(expanded ? "▾" : "▸");
    auto title = new ChannelTitle;
    title->setTextFormat(Qt::PlainText);
    title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    title->setName(name);
    auto countLabel = new QLabel("(" + QString::number(count) + ")");
    for (auto child : {static_cast<QWidget *>(icon), static_cast<QWidget *>(arrow),
                       static_cast<QWidget *>(title), static_cast<QWidget *>(countLabel)})
      child->setAttribute(Qt::WA_TransparentForMouseEvents);
    heading->addWidget(icon);
    heading->addWidget(arrow);
    heading->addWidget(title, 1);
    heading->addWidget(countLabel);
    expand->setToolTip(name + " (" + QString::number(count) + ")");
    expand->setAccessibleName(name + " (" + QString::number(count) + ")");
    expand->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    top->addWidget(expand, 1);
    auto mute = new QPushButton;
    mute->setFixedSize(26, 22);
    mute->setCheckable(true);
    mute->setChecked(groupMuted(id));
    mute->setIcon(speakerIcon(groupMuted(id)));
    mute->setToolTip(groupMuted(id) ? QCoreApplication::translate("WaveMixer", "Unmute group") : QCoreApplication::translate("WaveMixer", "Mute group"));
    top->addWidget(mute);
    layout->addLayout(top);
    auto volumeRow = new QHBoxLayout;
    auto volume = new QSlider(Qt::Horizontal);
    volume->setRange(0, 100);
    volume->setValue(groupVolume(id));
    volume->setAccessibleName(QCoreApplication::translate("WaveMixer", "Group volume"));
    volume->setToolTip(QCoreApplication::translate("WaveMixer", "Group volume"));
    auto percent = new QLabel(QString::number(groupVolume(id)) + "%");
    percent->setFixedWidth(40);
    percent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    volumeRow->addWidget(volume, 1);
    volumeRow->addWidget(percent);
    layout->addLayout(volumeRow);
    auto meter = new QProgressBar;
    meter->setTextVisible(false);
    meter->setRange(0, 100);
    meter->setFixedHeight(3);
    meter->setValue(0);
    meter->setAccessibleName(QCoreApplication::translate("WaveMixer", "Group audio level"));
    layout->addWidget(meter);
    groupMeters.insert(id, meter);
    connect(volume, &QSlider::valueChanged, this, [this, id, percent](int v) {
      percent->setText(QString::number(v) + "%");
      setGroupVolume(id, v);
    });
    connect(expand, &QPushButton::clicked, this, [this, id, expanded] {
      mix.setValue("expanded/" + id, !expanded);
      scheduleLayout();
    });
    connect(mute, &QPushButton::clicked, this, [this, id](bool on) { setGroupMuted(id, on); });
    frame->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(frame, &QWidget::customContextMenuRequested, this, [this, frame, id](QPoint p) {
      groupMenu(id, frame->mapToGlobal(p));
    });
    watchWheel(frame);
    grid->addWidget(frame, row, 0);
    groupStrips.insert(id, frame);
    int col = 1;
    for (auto out : outputs) {
      auto b = new Send;
      watchWheel(b);
      grid->addWidget(b, row, col++);
      groupRoutes.insert({id, out->id}, b);
      b->setVisible(effectVisible(out));
      b->setEmpty(groupMembers(id, out->id).isEmpty());
      connect(b->toggle, &QPushButton::clicked, this, [this, id, outId = out->id](bool on) {
        for (const auto &key : groupMembers(id, outId)) {
          auto cell = routes.value(key);
          if (cell && cell->toggle->isEnabled() && cell->toggle->isChecked() != on)
            cell->toggle->click();
        }
        refreshRoutes();
      });
      connect(b->gain, &QSlider::valueChanged, this, [this, id, outId = out->id](int v) {
        const int factor = groupVolume(id);
        if (!factor) return;
        const int base = qBound(0, qRound(v * 100.0 / factor), 100);
        for (const auto &key : groupMembers(id, outId)) {
          auto cell = routes.value(key);
          if (!cell || !cell->toggle->isChecked()) continue;
          const QString path = routeKey(key);
          if (routeMuted(key)) mix.setValue(path, base);
          else if (routeSetLevel(key.first, key.second, base)) mix.setValue(path, base);
        }
      });
      connect(b->mute, &QPushButton::clicked, this, [this, id, outId = out->id](bool on) {
        for (const auto &key : groupMembers(id, outId)) {
          auto cell = routes.value(key);
          if (!cell || !cell->toggle->isChecked()) continue;
          const QString snapshot = "groupSendSnapshots/" + id + "/" + outputs[outId]->profile
              + "/" + inputs[key.first]->profile;
          if (on) {
            mix.setValue(snapshot, routeMuted(key));
            setRouteMuted(key, true);
          } else {
            setRouteMuted(key, mix.value(snapshot, false).toBool());
            mix.remove(snapshot);
          }
        }
        refreshRoutes();
      });
    }
  }

  bool dirty = true;
  void refreshRoutes(bool restore = false) {
    if (restore)
      for (auto in : inputs) restoreRoutes(in);
    if (dirty) {
      qDeleteAll(routes); routes.clear();
      qDeleteAll(groupRoutes); groupRoutes.clear();
      groupMeters.clear();
      qDeleteAll(groupStrips); groupStrips.clear();
      int col = 1;
      for (auto out : outputs) {
        grid->addWidget(out, 0, col++);
        out->setVisible(effectVisible(out));
        if (!out->defaultAlias) out->mute->setEnabled(!out->filter && !masterMuted());
      }
      int row = 1;
      QSet<uint> placed;
      for (const auto &id : groupIds()) {
        bool hasVisibleMembers = false;
        for (auto in : inputs)
          if (groupOf(in->profile) == id && sourceVisible(in)) hasVisibleMembers = true;
        if (hideEmptyGroups->isChecked() && !hasVisibleMembers) continue;
        addGroupRow(id, row++);
        const bool expanded = mix.value("expanded/" + id, false).toBool();
        for (auto in : inputs) if (groupOf(in->profile) == id) {
          addInputRow(in, row++, expanded);
          placed.insert(in->id);
        }
      }
      for (auto in : inputs) if (!placed.contains(in->id) && groupOf(in->profile).isEmpty()) addInputRow(in, row++, true);
      dirty = false;
      schedulePin();
    }
    for (auto it = routes.begin(); it != routes.end(); ++it) {
      auto state = routeState(it.key().first, it.key().second);
      if ((it.key().first == DefaultInput || it.key().second == DefaultOutput) &&
          mix.value(routeKey(it.key()), -1).toInt() < 0 && state != qpwgraph_pipewire::Unavailable)
        state = qpwgraph_pipewire::Off;
      const bool muted = routeMuted(it.key());
      const int level = muted ? mix.value(routeKey(it.key()), 100).toInt()
          : routeLevel(it.key().first, it.key().second);
      it.value()->sync(state, level, muted);
    }
    for (auto it = groupRoutes.begin(); it != groupRoutes.end(); ++it) {
      const auto members = groupMembers(it.key().first, it.key().second);
      int linked = 0, available = 0, muted = 0, level = 100;
      for (const auto &key : members) {
        auto cell = routes.value(key);
        if (!cell) continue;
        if (cell->toggle->isEnabled()) ++available;
        if (cell->toggle->isChecked()) {
          ++linked;
          if (routeMuted(key)) ++muted;
          const int saved = mix.value(routeKey(key), -1).toInt();
          level = saved >= 0 ? saved : qMax(0, routeLevel(key.first, key.second));
        }
      }
      const auto state = !available ? qpwgraph_pipewire::Unavailable
          : linked == available ? qpwgraph_pipewire::On
          : linked ? qpwgraph_pipewire::Partial : qpwgraph_pipewire::Off;
      it.value()->setEmpty(members.isEmpty());
      if (members.isEmpty()) continue;
      const int factor = groupVolume(it.key().first);
      it.value()->sync(state, qRound(level * factor / 100.0), linked > 0 && muted == linked);
      if (!factor) it.value()->gain->setEnabled(false);
      it.value()->mute->setEnabled(linked > 0);
      it.value()->mute->setChecked(linked > 0 && muted == linked);
      it.value()->mute->setIcon(speakerIcon(linked > 0 && muted == linked));
    }
  }
  QLabel *status = new QLabel;
  QTimer timer;
  bool busy = false;
  Channel *get(uint32_t id, bool out) {
    seen.insert(id);
    auto &map = out ? outputs : inputs;
    if (!map.contains(id)) {
      static const QStringList colors = {"#55ddc1", "#72afff", "#c399ff",
                                         "#ffb875", "#ff89ab"};
      auto strip =
          new Channel(ctx, id, out, colors.at(map.size() % colors.size()));
      watchWheel(strip);
      strip->menuRequested = [this](Channel *ch, QPoint pos) { channelMenu(ch, pos); };
      map.insert(id, strip);
      dirty = true;
    }
    return map[id];
  }
  void prune(QMap<uint32_t, Channel *> &map) {
    for (auto id : map.keys())
      if (!seen.contains(id) && !map[id]->filter && !map[id]->defaultAlias && !(&map == &outputs && map[id]->recording)) {
        dirty = true;
        claimed.remove(map[id]->profile);
        if (&map == &outputs)
          for (auto in : inputs) in->restored.remove(id);
        delete map.take(id);
      }
    seen.clear();
  }
  static void sources(pa_context *c, const pa_source_info *i, int end, void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end < 0) m->rescan = true;
      auto op = pa_context_get_sink_input_info_list(c, streams, m);
      if (!op) {
        m->busy = false;
        m->rescan = true;
        m->requestClock.invalidate();
      }
      submit(op);
      return;
    }
    // Sink monitors already appear as outputs. Only expose capture devices here.
    if (i->monitor_of_sink != PA_INVALID_INDEX) return;
    auto ch = m->get(i->index, false);
    ch->capture = true;
    ch->systemName = QString::fromUtf8(i->name);
    ch->easyEffects = isEasyEffects(QString::fromUtf8(i->name)) || isEasyEffects(QString::fromUtf8(i->description));
    ch->sync(QString::fromUtf8(i->description), i->volume, i->mute);
    ch->gain->setEnabled(pa_cvolume_valid(&i->volume));
    static const QIcon icon = microphoneIcon();
    ch->appKey = keyFor({"capture", QString::fromUtf8(i->name)});
    ch->setAppIcon(icon);
    if (ch->appBadge) ch->appBadge->setToolTip(QCoreApplication::translate("WaveMixer", "Microphone"));
    m->identify(ch, "input-" + keyFor({"capture", QString::fromUtf8(i->name)}),
                i->volume, i->mute, pa_cvolume_valid(&i->volume));
    ch->setToolTip(QString::fromUtf8(i->name));
    ch->monitor(QString::fromUtf8(i->name));
  }
  void syncFilters() {
    QSet<uint32_t> found;
    for (const auto &node : pw->audioFilters()) {
      // Pulse streams already represented in the matrix must not be duplicated.
      if ((inputs.contains(node.serial) && !inputs[node.serial]->filter) ||
          (outputs.contains(node.serial) && !outputs[node.serial]->filter)) continue;
      found.insert(node.serial);
      for (bool out : {false, true}) {
        auto ch = get(node.serial, out);
        if (!ch->filter) {
          ch->filter = true;
          ch->profile = (out ? "output-" : "input-") + keyFor({"filter", node.name});
          ch->appKey = keyFor({"filter", node.name});
          ch->setAppIcon(QIcon::fromTheme("audio-x-generic", microphoneIcon()));
          ch->gain->setEnabled(false);
          ch->mute->setEnabled(false);
          dirty = true;
        }
        if (ch->easyEffects != node.easyEffects) {
          ch->easyEffects = node.easyEffects;
          dirty = true;
        }
        ch->originalName = node.name;
        ch->displayName(mix.value(ch->profile + "/alias").toString());
      }
    }
    bool easyActive = false;
    for (auto ch : inputs) if (ch->easyEffects) easyActive = true;
    for (auto ch : outputs) if (ch->easyEffects) easyActive = true;
    showEasyEffects->setVisible(easyActive);
    for (auto *map : {&inputs, &outputs}) {
      for (auto id : map->keys()) if ((*map)[id]->filter && !found.contains(id)) {
        delete map->take(id);
        dirty = true;
      }
    }
  }
  QSet<uint32_t> recordingSeen;
  static void recordings(pa_context *, const pa_source_output_info *i, int end, void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end < 0) m->rescan = true;
      if (end > 0) {
        for (auto id : m->outputs.keys()) {
          auto ch = m->outputs[id];
          if (ch->recording && !m->recordingSeen.contains(id)) {
            m->claimed.remove(ch->profile);
            for (auto in : m->inputs) in->restored.remove(id);
            delete m->outputs.take(id);
            m->dirty = true;
          }
        }
        m->syncFilters();
        m->syncDefaults();
        m->refreshRoutes(true);
        m->restoreVirtuals();
        m->mix.sync();
      }
      m->recordingSeen.clear();
      m->busy = false;
      m->requestClock.invalidate();
      m->status->setText(QCoreApplication::translate("WaveMixer", "Channels: %1 / Outputs: %2")
          .arg(m->inputs.size()).arg(m->outputs.size()));
      return;
    }
    const QString streamName = QString::fromUtf8(i->name);
    const QString app = QString::fromUtf8(pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME));
    if (streamName == "Wave peak" || app == "qpwgraph Wave") return;
    m->recordingSeen.insert(i->index);
    auto ch = m->get(i->index, true);
    ch->recording = true;
    const QString label = app.isEmpty() ? streamName : app;
    ch->sync(label, i->volume, i->mute);
    ch->gain->setEnabled(i->has_volume && i->volume_writable);
    m->identify(ch, "output-" + keyFor({"recording", app, streamName}),
                i->volume, i->mute, i->has_volume && i->volume_writable);
    ch->setToolTip(streamName);
  }
  static void streams(pa_context *, const pa_sink_input_info *i, int end,
                      void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end < 0) {
        m->rescan = true;
        m->busy = false;
        m->requestClock.invalidate();
        return;
      }
      m->prune(m->inputs);
      m->recordingSeen.clear();
      auto op = pa_context_get_source_output_info_list(m->ctx, recordings, m);
      if (!op) {
        m->busy = false;
        m->rescan = true;
        m->requestClock.invalidate();
      }
      submit(op);
      return;
    }
    auto ch = m->get(i->index, false);
    auto app = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME);
    QString name = QString::fromUtf8(app ? app : i->name);
    ch->easyEffects = isEasyEffects(name);
    if (name == "OBS")
      name += " · " + QString::fromUtf8(i->name);
    ch->sync(name, i->volume, i->mute);
    ch->gain->setEnabled(i->has_volume && i->volume_writable);
    auto prop = [i](const char *name) {
      return QString::fromUtf8(pa_proplist_gets(i->proplist, name));
    };
    QString appId = prop(PA_PROP_APPLICATION_ID);
    if (appId.isEmpty()) appId = prop(PA_PROP_APPLICATION_PROCESS_BINARY);
    const QString binary = prop(PA_PROP_APPLICATION_PROCESS_BINARY);
    QString identity = prop(PA_PROP_APPLICATION_ID).trimmed().toLower();
    if (identity.endsWith(".desktop")) identity.chop(8);
    if (identity.isEmpty()) identity = QString::fromUtf8(app ? app : i->name).trimmed().toLower();
    if (identity.isEmpty()) identity = binary.trimmed().toLower();
    ch->appKey = keyFor({identity});
    if (ch->setAppIcon(applicationIcon(prop(PA_PROP_APPLICATION_ICON_NAME), appId, binary,
                                       QString::fromUtf8(app ? app : i->name))))
      m->dirty = true;
    m->identify(ch, "input-" + keyFor({appId, name, prop(PA_PROP_MEDIA_ROLE)}),
                i->volume, i->mute, i->has_volume && i->volume_writable);
    ch->setToolTip(QString::fromUtf8(i->name));
    auto sink = m->outputs.value(i->sink);
    ch->monitor(sink ? sink->device : QString());
  }
  static void sinks(pa_context *c, const pa_sink_info *i, int end, void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end < 0) {
        m->busy = false;
        m->rescan = true;
        m->requestClock.invalidate();
        return;
      }
      m->prune(m->outputs);
      m->seen.clear();
      auto op = pa_context_get_source_info_list(c, sources, m);
      if (!op) {
        m->busy = false;
        m->rescan = true;
        m->requestClock.invalidate();
      }
      submit(op);
      return;
    }
    auto ch = m->get(i->index, true);
    ch->ownerModule = i->owner_module;
    ch->systemName = QString::fromUtf8(i->name);
    ch->easyEffects = isEasyEffects(QString::fromUtf8(i->name)) || isEasyEffects(QString::fromUtf8(i->description));
    const QString sinkName = QString::fromUtf8(i->name);
    ch->virtualName = sinkName.startsWith("wave_mixer_") &&
        m->mix.contains("virtuals/" + sinkName) ? sinkName : QString();
    ch->sync(QString::fromUtf8(i->description), i->volume, i->mute);
    m->identify(ch, "output-" + keyFor({QString::fromUtf8(i->name)}),
                i->volume, i->mute, true);
    ch->monitor(QString::fromUtf8(i->monitor_source_name));
  }
  void resetAudio() {
    claimed.clear();
    subscribed = false;
    rescan = true;
    dirty = true;
    qDeleteAll(routes);
    routes.clear();
    qDeleteAll(groupRoutes);
    groupRoutes.clear();
    groupMeters.clear();
    qDeleteAll(groupStrips);
    groupStrips.clear();
    qDeleteAll(inputs);
    inputs.clear();
    qDeleteAll(outputs);
    outputs.clear();
    if (ctx) {
      pa_context_disconnect(ctx);
      pa_context_unref(ctx);
      ctx = nullptr;
    }
    qDeleteAll(virtualRequests);
    virtualRequests.clear();
    virtualRetry.invalidate();
    busy = false;
    seen.clear();
    requestClock.invalidate();
    scanClock.invalidate();
    graphClock.invalidate();
    reconnectClock.restart();
  }
  void pump() {
    if (!ctx) {
      if (reconnectClock.isValid() && reconnectClock.elapsed() < 500)
        return;
      ctx = pa_context_new(pa_mainloop_get_api(loop), "qpwgraph Wave");
      pa_context_connect(ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
    }
    QElapsedTimer drain;
    drain.start();
    for (int n = 0; n < 512 && drain.elapsed() < 5; ++n)
      if (pa_mainloop_iterate(loop, 0, nullptr) <= 0) break;
    auto state = pa_context_get_state(ctx);
    if (!PA_CONTEXT_IS_GOOD(state)) {
      resetAudio();
      status->setText(QCoreApplication::translate("WaveMixer", "Waiting for pipewire-pulse…"));
      return;
    }
    if (state != PA_CONTEXT_READY)
      return;
    if (!subscribed) {
      pa_context_set_subscribe_callback(ctx, changed, this);
      submit(pa_context_subscribe(ctx, pa_subscription_mask_t(
          PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SINK_INPUT | PA_SUBSCRIPTION_MASK_SOURCE | PA_SUBSCRIPTION_MASK_SOURCE_OUTPUT |
          PA_SUBSCRIPTION_MASK_SERVER), nullptr, nullptr));
      subscribed = true;
    }
    // Recover if a list request never completes.
    if (busy && requestClock.isValid() && requestClock.elapsed() > 5000) {
      resetAudio();
      status->setText(QCoreApplication::translate("WaveMixer", "Reconnecting to pipewire-pulse…"));
      return;
    }
    // Coalesce bursts without postponing the first update indefinitely.
    if (!busy && (!scanClock.isValid() ||
        (rescan && scanClock.elapsed() >= 80) || scanClock.elapsed() >= 1000)) {
      rescan = false;
      scanClock.start();
      requestClock.start();
      busy = true;
      seen.clear();
      submit(pa_context_get_server_info(ctx, serverInfo, this));
      auto op = pa_context_get_sink_info_list(ctx, sinks, this);
      if (!op) {
        busy = false;
        rescan = true;
        requestClock.invalidate();
      }
      submit(op);
    }
    // The PipeWire registry can catch up after the Pulse list completes.
    if (!busy && (!graphClock.isValid() || graphClock.elapsed() >= 250)) {
      graphClock.start();
      refreshRoutes(true);
    }
    syncDefaultControls();
    const double seconds = meterClock.isValid()
        ? qMin(1.0, meterClock.restart() / 1000.0) : 0.016;
    if (!meterClock.isValid()) meterClock.start();
    const float decay = float(std::exp(-seconds / 0.11));
    // Estimate group activity from the member peaks without creating extra audio streams.
    for (auto it = groupMeters.begin(); it != groupMeters.end(); ++it) {
      double power = 0;
      if (!groupMuted(it.key()) && groupVolume(it.key()) > 0) {
        for (auto ch : inputs)
          if (groupOf(ch->profile) == it.key() && !ch->mute->isChecked())
            power += double(ch->level) * ch->level;
      }
      const float level = float(std::sqrt(power));
      it.value()->setValue(qBound(0, int(100 + 40 * std::log10(qMax(.001f, level))), 100));
    }
    auto draw = [decay](Channel *ch) {
      if (!ch->device.isEmpty()) ch->monitor(ch->device);
      ch->peak->setValue(
          qBound(0, int(100 + 40 * std::log10(qMax(.001f, ch->level))), 100));
      ch->level *= decay;
    };
    for (auto ch : inputs)
      draw(ch);
    for (auto ch : outputs)
      draw(ch);
  }
  bool eventFilter(QObject *obj, QEvent *e) override {
    if (scrollArea && obj == scrollArea->widget() &&
        (e->type() == QEvent::LayoutRequest || e->type() == QEvent::Resize))
      schedulePin();
    if (e->type() == QEvent::Wheel && scrollArea) {
      auto wheel = static_cast<QWheelEvent *>(e);
      auto bar = scrollArea->horizontalScrollBar();
      if (wheel->modifiers().testFlag(Qt::ShiftModifier) &&
          bar->maximum() > bar->minimum()) {
        const auto pixels = wheel->pixelDelta();
        const auto angles = wheel->angleDelta();
        double delta = !pixels.isNull() ? (pixels.x() ? pixels.x() : pixels.y())
            : (angles.x() ? angles.x() : angles.y()) / 120.0 *
              bar->singleStep() * QApplication::wheelScrollLines();
        horizontalRemainder += delta;
        const int steps = int(horizontalRemainder);
        horizontalRemainder -= steps;
        bar->setValue(bar->value() - steps);
        e->accept();
        return true;
      }
    }
    if (e->type() == QEvent::ContextMenu && scrollArea &&
        (obj == scrollArea->viewport() || obj == scrollArea->widget())) {
      backgroundMenu(static_cast<QContextMenuEvent *>(e)->globalPos());
      e->accept();
      return true;
    }
    if (obj == parentWidget() && e->type() == QEvent::Resize)
      setGeometry(parentWidget()->rect());
    return false;
  }
  void showEvent(QShowEvent *) override {
    raise();
    rescan = true;
  }

public:
  explicit Mixer(QMainWindow *win, qpwgraph_pipewire *backend)
      : QWidget(win), pw(backend) {
    setObjectName("wave");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(R"(
 QWidget#wave{background:#12141b}
 #wave QWidget{color:#e5e8f4;font-size:13px}
 #wave QLabel#brand{font-size:21px;font-weight:700}
 #wave QLabel#caption{background:#12141b;font-size:11px;font-weight:700;letter-spacing:2px;color:#969db4}
 #wave QFrame#strip{background:#222632;border-radius:10px}
 #wave QFrame#strip[hiddenSource="true"]{border:1px dashed #778096}
 #wave QFrame#strip[grouped="true"]{border-left:3px solid #55ddc1}
 #wave QFrame#strip[groupHeader="true"]{background:#293b40;border:1px solid #40736d}
 #wave QFrame#cell[grouped="true"]{border-left:2px solid #39796e}
 #wave QPushButton{background:#303647;border:0;border-radius:6px;padding:2px}
 #wave QPushButton:hover{background:#414b63}
 #wave QPushButton:checked{background:#903e55}
 #wave QFrame#cell{background:#1d212c;border-radius:8px}
 #wave QFrame#cell:hover{background:#252b39}
 #wave QFrame#cell[empty="true"],#wave QFrame#cell[empty="true"]:hover{background:#1d212c}
 #wave QFrame#cell[muted="true"]{background:#392229}
 #wave QPushButton#routeMute:checked{background:#b52f45}
 #wave QPushButton#send{background:transparent;color:#929db7;font-size:12px;border-radius:5px}
 #wave QSlider::sub-page:horizontal{background:#7598ff}
 #wave #cell QSlider::sub-page:horizontal{background:#54dcb0}
 #wave QSlider::handle:horizontal:disabled{background:#394151}
 #wave #cell QLabel{color:#c6cfe3;font-size:12px}
 #wave QPushButton#send:hover{background:#30394a;color:white}
 #wave QPushButton#send:disabled{color:#454b59}
 #wave QPushButton#send:checked{background:#223f42;color:#66ebc2;font-size:13px;font-weight:600;border:1px solid #32665e}
 #wave QPushButton#send:checked:hover{background:#315654}
 #wave QScrollArea,#wave QScrollArea>QWidget>QWidget,#wave QScrollArea>QWidget{background:transparent;border:none}
 #wave QSlider::groove:horizontal{background:#101219;height:5px}
 #wave QSlider::handle:horizontal{background:#eef1fa;width:12px;margin:-6px 0;border-radius:4px}
 #wave QScrollBar{background:#151823;border:none;width:9px;height:9px}
 #wave QScrollBar::handle{background:#48516a;border-radius:4px;min-width:28px;min-height:28px}
 #wave QScrollBar::add-line,#wave QScrollBar::sub-line{width:0;height:0}
 #wave QScrollBar::add-page,#wave QScrollBar::sub-page{background:none}
 #wave QProgressBar{background:#11151e;border:0}
 #wave QProgressBar::chunk{background:#3ad7a8}
 )");
    auto layout = new QVBoxLayout(this);
    layout->setContentsMargins(24, 18, 24, 16);
    layout->setSpacing(12);
    auto menus = new QMenuBar(this);
    menus->setNativeMenuBar(false);
    auto mixer = menus->addMenu(QCoreApplication::translate("WaveMixer", "&Mixer"));
    mixer->addAction(QCoreApplication::translate("WaveMixer", "Create virtual output…"), this, &Mixer::createVirtual);
    mixer->addAction(QCoreApplication::translate("WaveMixer", "Create group…"), this, [this] { createGroup(); });
    mixer->addAction(win->findChild<QAction *>("graphOptionsAction"));
    auto startup = mixer->addAction(QCoreApplication::translate("WaveMixer", "Start at login"));
    startup->setCheckable(true);
    startup->setChecked(QFile::exists(startupFile()));
    if (QFile::exists("/.flatpak-info")) {
      startup->setEnabled(false);
      startup->setToolTip(QCoreApplication::translate("WaveMixer", "Configure startup in your desktop settings for Flatpak"));
    }
    connect(startup, &QAction::toggled, this, [this, startup](bool on) {
      setStartup(on, startup);
    });
    auto language = mixer->addMenu(QCoreApplication::translate("WaveMixer", "Language"));
    auto languages = new QActionGroup(language);
    languages->setExclusive(true);
    const QString currentLanguage = QSettings("wave-mixer", "language").value("ui", "system").toString();
    const QList<QPair<QString, QString>> choices = {
        {"system", QCoreApplication::translate("WaveMixer", "System default")},
        {"en", "English"}, {"ru", QStringLiteral("Русский")}};
    for (const auto &choice : choices) {
      auto item = language->addAction(choice.second);
      languages->addAction(item);
      item->setCheckable(true);
      item->setChecked(currentLanguage == choice.first);
      connect(item, &QAction::triggered, this, [this, choice] {
        QSettings settings("wave-mixer", "language");
        settings.setValue("ui", choice.first);
        settings.sync();
        QMessageBox::information(this,
            QCoreApplication::translate("WaveMixer", "Language"),
            QCoreApplication::translate("WaveMixer", "Restart Wave Mixer to apply the language change."));
      });
    }
    mixer->addAction(QCoreApplication::translate("WaveMixer", "Minimize"), win, &QWidget::showMinimized);
    mixer->addSeparator();
    mixer->addAction(win->findChild<QAction *>("graphQuitAction"));
    auto view = menus->addMenu(QCoreApplication::translate("WaveMixer", "&View"));
    view->addAction(QCoreApplication::translate("WaveMixer", "PipeWire Graph"), this, &QWidget::hide);
    view->addAction(win->findChild<QAction *>("viewFullscreenAction"));
    auto help = menus->addMenu(QCoreApplication::translate("WaveMixer", "&Help"));
    help->addAction(QCoreApplication::translate("WaveMixer", "Project and releases"), this, [] {
      QDesktopServices::openUrl(QUrl("https://github.com/EvilToasterDBU/wave-mixer"));
    });
    help->addAction(win->findChild<QAction *>("helpAboutAction"));
    help->addAction(win->findChild<QAction *>("helpAboutQtAction"));
    menus->setStyleSheet(R"(
      #wave QMenuBar, #wave QMenu {
        background: #222632;
        color: #eef1fa;
      }
      #wave QMenuBar::item, #wave QMenu::item {
        padding: 6px 12px;
        background: transparent;
        color: #eef1fa;
      }
      #wave QMenuBar::item:selected, #wave QMenuBar::item:pressed,
      #wave QMenu::item:selected {
        background: #405070;
        color: #ffffff;
      }
      #wave QMenuBar::item:disabled, #wave QMenu::item:disabled {
        color: #99a3ba;
      }
    )");
    layout->setMenuBar(menus);
    auto header = new QHBoxLayout;
    auto brand = new QLabel("≋  Wave Mixer");
    brand->setObjectName("brand");
    header->addWidget(brand);
    header->addStretch();
    header->addWidget(status);
    showHidden->setCheckable(true);
    showHidden->setText(QCoreApplication::translate("WaveMixer", "Show hidden"));
    connect(showHidden, &QPushButton::toggled, this, [this](bool on) {
      showHidden->setText(on ? QCoreApplication::translate("WaveMixer", "Hide hidden")
                             : QCoreApplication::translate("WaveMixer", "Show hidden"));
      scheduleLayout();
    });
    header->addWidget(showHidden);
    showEasyEffects->setCheckable(true);
    showEasyEffects->setChecked(mix.value("ui/showEasyEffects", true).toBool());
    showEasyEffects->setText(QCoreApplication::translate("WaveMixer", "EasyEffects nodes"));
    showEasyEffects->setVisible(false);
    connect(showEasyEffects, &QPushButton::toggled, this, [this](bool on) {
      mix.setValue("ui/showEasyEffects", on);
      scheduleLayout();
    });
    header->addWidget(showEasyEffects);
    hideEmptyGroups->setCheckable(true);
    hideEmptyGroups->setChecked(mix.value("ui/hideEmptyGroups", false).toBool());
    hideEmptyGroups->setText(QCoreApplication::translate("WaveMixer", "Hide empty groups"));
    connect(hideEmptyGroups, &QPushButton::toggled, this, [this](bool on) {
      mix.setValue("ui/hideEmptyGroups", on);
      scheduleLayout();
    });
    header->addWidget(hideEmptyGroups);
    masterMute->setCheckable(true);
    masterMute->setFixedSize(32, 28);
    updateMasterButton();
    connect(masterMute, &QPushButton::clicked, this, [this](bool on) { setMasterMuted(on); });
    header->addWidget(masterMute);
    auto graph = new QPushButton(QCoreApplication::translate("WaveMixer", "  PipeWire Graph  →  "));
    header->addSpacing(15);
    header->addWidget(graph);
    auto defaults = new QHBoxLayout;
    defaults->addWidget(new QLabel(QCoreApplication::translate("WaveMixer", "System output")));
    defaults->addWidget(outputSelector);
    defaults->addWidget(new QLabel(QCoreApplication::translate("WaveMixer", "System microphone")));
    defaults->addWidget(inputSelector);
    defaults->addStretch();
    auto changeDefault = [this](QComboBox *box, bool output) {
      const auto name = box->currentData().toString().toUtf8();
      if (name.isEmpty() || !ctx) return;
      submit(output ? pa_context_set_default_sink(ctx, name.constData(), nullptr, nullptr)
                    : pa_context_set_default_source(ctx, name.constData(), nullptr, nullptr));
      rescan = true;
    };
    connect(outputSelector, &QComboBox::activated, this, [this, changeDefault](int) { changeDefault(outputSelector, true); });
    connect(inputSelector, &QComboBox::activated, this, [this, changeDefault](int) { changeDefault(inputSelector, false); });
    layout->addLayout(header);
    layout->addLayout(defaults);
    graph->setMinimumHeight(32);
    auto scroll = scrollArea = new QScrollArea;
    auto content = new QWidget;
    connect(scroll->verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) { pinInputColumn(); schedulePin(); });
    connect(scroll->horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this](int) { pinInputColumn(); schedulePin(); });
    scroll->viewport()->installEventFilter(this);
    content->installEventFilter(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(7);
    grid->setAlignment(Qt::AlignTop | Qt::AlignLeft);
    auto corner = new QLabel(QCoreApplication::translate("WaveMixer", "INPUTS  →  OUTPUTS"));
    corner->setFixedWidth(MixerColumnWidth);
    corner->setObjectName("caption");
    corner->setAlignment(Qt::AlignCenter);
    grid->addWidget(corner, 0, 0);
    content->setLayout(grid);
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    layout->addWidget(scroll, 1);
    auto hint =
        new QLabel(QCoreApplication::translate("WaveMixer",
            "＋  Add output      ✓  Disconnect this output      ·      Routes and levels are saved automatically"));
    hint->setStyleSheet("color:#a1abc1");
    layout->addWidget(hint);
    connect(graph, &QPushButton::clicked, this, &QWidget::hide);
    auto action = win->menuBar()->addAction("Wave Mixer");
    action->setShortcut(QKeySequence("Ctrl+Shift+M"));
    connect(action, &QAction::triggered, this,
            [this] { setVisible(isHidden()); });
    connect(&timer, &QTimer::timeout, this, &Mixer::pump);
    timer.start(16);
    win->installEventFilter(this);
    setGeometry(win->rect());
  }
  ~Mixer() override {
    resetAudio();
    pa_mainloop_free(loop);
  }
};
} // namespace
void installMixer(QMainWindow *win, qpwgraph_pipewire *pw) {
  win->resize(win->size().expandedTo(QSize(1280, 850)));
  new Mixer(win, pw);
}
