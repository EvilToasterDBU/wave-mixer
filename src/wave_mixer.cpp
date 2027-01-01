// SPDX-License-Identifier: GPL-2.0-or-later
#include "qpwgraph_pipewire.h"
#include <QtWidgets>
#include <cmath>
#include <functional>
#include <pulse/pulseaudio.h>

namespace {
constexpr int MixerColumnWidth = 220;
void submit(pa_operation *op) {
  if (op)
    pa_operation_unref(op);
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
  QString profile;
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
    box->addWidget(title);
    gain = new QSlider(Qt::Horizontal);
    gain->setRange(0, 100);
    gain->setMinimumWidth(42);
    auto row = new QHBoxLayout;
    mute->setCheckable(true);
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
    connect(gain, &QSlider::valueChanged, this, [this](int v) {
      pending.restart();
      value->setText(QString::number(v) + "%");
      pa_cvolume_scale(&volume, v * PA_VOLUME_NORM / 100);
      submit(output ? pa_context_set_sink_volume_by_index(context, id, &volume,
                                                          nullptr, nullptr)
                    : pa_context_set_sink_input_volume(context, id, &volume,
                                                       nullptr, nullptr));
    });
    connect(mute, &QPushButton::clicked, this, [this](bool on) {
      pending.restart();
      submit(output ? pa_context_set_sink_mute_by_index(context, id, on,
                                                        nullptr, nullptr)
                    : pa_context_set_sink_input_mute(context, id, on, nullptr,
                                                     nullptr));
    });
    for (auto child : findChildren<QWidget *>()) child->installEventFilter(this);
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
    if (!output && pa_stream_set_monitor_stream(meter, id) < 0) {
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
    int v = qRound(pa_cvolume_max(&vol) * 100.0 / PA_VOLUME_NORM);
    QSignalBlocker block(gain);
    gain->setValue(v);
    value->setText(QString::number(v) + "%");
    mute->setChecked(muted);
    mute->setText(muted ? "×" : "♪");
  }
  void displayName(const QString &alias) {
    title->setProperty("alias", alias);
    const QString name = alias.isEmpty() ? originalName : alias;
    title->setName(name);
  }
};

struct Send : QFrame {
  QPushButton *toggle = new QPushButton;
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
    top->addStretch();
    top->addWidget(value);
    layout->addLayout(top);
    gain->setRange(0, 100);
    gain->setMinimumHeight(18);
    layout->addWidget(gain);
    connect(gain, &QSlider::valueChanged, this,
            [this](int v) { value->setText(QString::number(v) + "%"); });
  }
  void sync(qpwgraph_pipewire::Route state, int volume) {
    const bool active = state == qpwgraph_pipewire::On;
    toggle->setEnabled(state != qpwgraph_pipewire::Unavailable);
    toggle->setChecked(active);
    toggle->setText(active                                ? QCoreApplication::translate("WaveMixer", "✓  Linked")
                    : state == qpwgraph_pipewire::Partial ? QCoreApplication::translate("WaveMixer", "Complete")
                    : toggle->isEnabled()                 ? QCoreApplication::translate("WaveMixer", "+  Add")
                                                          : "—");
    toggle->ensurePolished();
    toggle->setMinimumWidth(qMax(75, toggle->sizeHint().width() + 4));
    gain->setEnabled(active);
    if (!gain->isSliderDown()) {
      QSignalBlocker block(gain);
      gain->setValue(active ? volume : 0);
      value->setText(active ? QString::number(volume) + "%" : "");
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

  void watchWheel(QWidget *widget) {
    widget->installEventFilter(this);
    for (auto child : widget->findChildren<QWidget *>())
      child->installEventFilter(this);
  }
  using Pair = QPair<uint, uint>;
  QMap<Pair, Send *> routes;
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
    } else if (remove && selected == remove) removeVirtual(ch);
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
    ch->displayName(mix.value(profile + "/alias").toString());
    ch->volume = volume;
    const auto volumeKey = profile + "/volume";
    const auto muteKey = profile + "/mute";
    if (mix.contains(muteKey) && mix.value(muteKey).toBool() != muted)
      ch->mute->click();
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
    connect(ch->gain, &QSlider::valueChanged, ch,
            [this, volumeKey](int v) { mix.setValue(volumeKey, v); });
    connect(ch->mute, &QPushButton::clicked, ch,
            [this, muteKey](bool on) { mix.setValue(muteKey, on); });
  }

  QString routeKey(const Pair &key) const {
    return inputs[key.first]->profile + "/routes/" + outputs[key.second]->profile;
  }

  void restoreRoutes(Channel *in) {
    using PW = qpwgraph_pipewire;
    // Finish known sends first, so that the original default can be removed
    // without losing the source while another destination is being linked.
    for (bool enabled : {true, false}) {
      for (auto out : outputs) {
        if (in->restored.contains(out->id)) continue;
        const QString path = routeKey({in->id, out->id});
        const auto state = pw->audioRoute(in->id, out->id);
        if (state == PW::Unavailable) continue;
        if (!mix.contains(path)) {
          if (state == PW::Partial) continue;
          // Session managers may link a new stream after publishing its node.
          // Avoid saving an initial, transient absence as a permanent disconnect.
          if (state == PW::Off &&
              (in->discovered.elapsed() < 500 || out->discovered.elapsed() < 500))
            continue;
          mix.setValue(path, state == PW::On ? pw->routeVolume(in->id, out->id) : -1);
        }
        const int level = mix.value(path).toInt();
        if ((level >= 0) != enabled) continue;
        if (enabled) {
          if (state != PW::On && pw->audioRoute(in->id, out->id, 1) != PW::On)
            continue;
          if (!pw->setRouteVolume(in->id, out->id, level)) continue;
        } else if (state != PW::Off && pw->audioRoute(in->id, out->id, 0) != PW::Off)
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
        facility == PA_SUBSCRIPTION_EVENT_SERVER)
      m->rescan = true;
  }
  bool dirty = true;
  void refreshRoutes(bool restore = false) {
    if (restore)
      for (auto in : inputs) restoreRoutes(in);
    if (dirty) {
      qDeleteAll(routes);
      routes.clear();
      int col = 1;
      for (auto out : outputs)
        grid->addWidget(out, 0, col++);
      int row = 1;
      for (auto in : inputs) {
        grid->addWidget(in, row, 0);
        col = 1;
        for (auto out : outputs) {
          Pair key(in->id, out->id);
          auto b = new Send;
          watchWheel(b);
          auto label = in->title->toolTip() + " → " + out->title->toolTip();
          b->setToolTip(label);
          b->gain->setAccessibleName(label);
          b->toggle->setAccessibleName(label + " link");
          connect(b->gain, &QSlider::valueChanged, this, [this, key, b](int v) {
            if (pw->setRouteVolume(key.first, key.second, v)) {
              mix.setValue(routeKey(key), v);
            } else {
              status->setText(QCoreApplication::translate("WaveMixer", "Could not adjust route · check PipeWire Graph"));
              QSignalBlocker block(b->gain);
              int actual = pw->routeVolume(key.first, key.second);
              b->gain->setValue(actual);
              b->value->setText(QString::number(actual) + "%");
            }
          });
          grid->addWidget(b, row, col++);
          routes.insert(key, b);
          connect(b->toggle, &QPushButton::clicked, this, [this, key](bool on) {
            auto result = pw->audioRoute(key.first, key.second, on);
            if (result == (on ? qpwgraph_pipewire::On : qpwgraph_pipewire::Off)) {
              inputs[key.first]->restored.insert(key.second);
              mix.setValue(routeKey(key), on ? 100 : -1);
            } else
              status->setText(QCoreApplication::translate("WaveMixer", "Route incomplete · check PipeWire Graph"));
            refreshRoutes();
          });
        }
        ++row;
      }
      dirty = false;
    }
    for (auto it = routes.begin(); it != routes.end(); ++it) {
      auto state = pw->audioRoute(it.key().first, it.key().second);
      it.value()->sync(state, pw->routeVolume(it.key().first, it.key().second));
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
      if (!seen.contains(id)) {
        dirty = true;
        claimed.remove(map[id]->profile);
        if (&map == &outputs)
          for (auto in : inputs) in->restored.remove(id);
        delete map.take(id);
      }
    seen.clear();
  }
  static void streams(pa_context *, const pa_sink_input_info *i, int end,
                      void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end < 0) m->rescan = true;
      if (end > 0)
        m->prune(m->inputs);
      if (end > 0) {
        m->refreshRoutes(true);
        m->restoreVirtuals();
        m->mix.sync();
      }
      m->busy = false;
      m->requestClock.invalidate();
      m->status->setText(QCoreApplication::translate("WaveMixer", "Channels: %1 / Outputs: %2")
                             .arg(m->inputs.size())
                             .arg(m->outputs.size()));
      return;
    }
    auto ch = m->get(i->index, false);
    auto app = pa_proplist_gets(i->proplist, PA_PROP_APPLICATION_NAME);
    QString name = QString::fromUtf8(app ? app : i->name);
    if (name == "OBS")
      name += " · " + QString::fromUtf8(i->name);
    ch->sync(name, i->volume, i->mute);
    ch->gain->setEnabled(i->has_volume && i->volume_writable);
    auto prop = [i](const char *name) {
      return QString::fromUtf8(pa_proplist_gets(i->proplist, name));
    };
    QString appId = prop(PA_PROP_APPLICATION_ID);
    if (appId.isEmpty()) appId = prop(PA_PROP_APPLICATION_PROCESS_BINARY);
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
      auto op = pa_context_get_sink_input_info_list(c, streams, m);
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
          PA_SUBSCRIPTION_MASK_SINK | PA_SUBSCRIPTION_MASK_SINK_INPUT |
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
    const double seconds = meterClock.isValid()
        ? qMin(1.0, meterClock.restart() / 1000.0) : 0.016;
    if (!meterClock.isValid()) meterClock.start();
    const float decay = float(std::exp(-seconds / 0.11));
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
 #wave QLabel#caption{font-size:11px;font-weight:700;letter-spacing:2px;color:#969db4}
 #wave QFrame#strip{background:#222632;border-radius:10px}
 #wave QPushButton{background:#303647;border:0;border-radius:6px;padding:2px}
 #wave QPushButton:hover{background:#414b63}
 #wave QPushButton:checked{background:#903e55}
 #wave QFrame#cell{background:#1d212c;border-radius:8px}
 #wave QFrame#cell:hover{background:#252b39}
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
    auto graph = new QPushButton(QCoreApplication::translate("WaveMixer", "  PipeWire Graph  →  "));
    header->addSpacing(15);
    header->addWidget(graph);
    layout->addLayout(header);
    graph->setMinimumHeight(32);
    auto scroll = scrollArea = new QScrollArea;
    auto content = new QWidget;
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
