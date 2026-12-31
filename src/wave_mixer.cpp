// SPDX-License-Identifier: GPL-2.0-or-later
#include <QtWidgets>
#include <cmath>
#include <pulse/pulseaudio.h>

namespace {
void submit(pa_operation *op) {
  if (op)
    pa_operation_unref(op);
}

class Scale : public QWidget {
public:
  Scale() { setFixedWidth(28); }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setFont(QFont("Sans", 8));
    for (int i = 0; i <= 20; ++i) {
      int y = 8 + (height() - 16) * i / 20;
      p.setPen(QColor("#586075"));
      p.drawLine(0, y, i % 4 ? 3 : 7, y);
      if (i % 4 == 0) {
        p.setPen(QColor("#a2aac0"));
        p.drawText(9, y + 4, QString::number(100 - i * 5));
      }
    }
  }
};

struct Channel : QFrame {
  pa_context *context;
  uint32_t id;
  bool output;
  pa_cvolume volume{};
  pa_stream *meter = nullptr;
  QString device;
  QLabel *title = new QLabel, *value = new QLabel;
  QComboBox *route = new QComboBox;
  QPushButton *mute = new QPushButton("Mute");
  QProgressBar *peak = new QProgressBar;
  QSlider *gain;
  QElapsedTimer pending;
  float level = 0;

  Channel(pa_context *c, uint32_t index, bool sink, QString color)
      : context(c), id(index), output(sink) {
    setObjectName("strip");
    auto box = new QBoxLayout(
        output ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, this);
    box->setContentsMargins(14, 12, 14, 12);
    if (!output)
      setFixedWidth(174);
    title->setTextFormat(Qt::PlainText);
    title->setFixedWidth(output ? 220 : 144);
    title->setStyleSheet("font-weight:600;color:" + color);
    box->addWidget(title);
    if (!output)
      box->addWidget(route);
    else {
      route->setParent(this);
      route->hide();
    }
    auto axis = output ? Qt::Horizontal : Qt::Vertical;
    gain = new QSlider(axis);
    gain->setRange(0, 100);
    peak->setOrientation(axis);
    peak->setTextVisible(false);
    peak->setRange(0, 100);
    peak->setValue(0);
    auto controls = new QHBoxLayout;
    if (output) {
      peak->setFixedSize(130, 6);
      gain->setMinimumWidth(140);
    } else {
      peak->setFixedWidth(7);
      controls->addStretch();
      gain->setMinimumHeight(155);
      gain->setFixedWidth(36);
    }
    controls->addWidget(peak);
    controls->addSpacing(12);
    controls->addWidget(gain, output ? 1 : 0);
    if (!output)
      controls->addWidget(new Scale);
    if (!output)
      controls->addStretch();
    box->addLayout(controls, 1);
    value->setAlignment(Qt::AlignCenter);
    if (output)
      value->setFixedWidth(62);
    box->addWidget(value);
    mute->setCheckable(true);
    if (output)
      mute->setFixedWidth(80);
    box->addWidget(mute);
    connect(gain, &QSlider::valueChanged, this, [this](int v) {
      pending.restart();
      value->setText(QString::number(v) + " %");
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
    connect(route, qOverload<int>(&QComboBox::activated), this, [this](int i) {
      pending.restart();
      submit(pa_context_move_sink_input_by_index(
          context, id, route->itemData(i).toUInt(), nullptr, nullptr));
    });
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
    stopMeter();
    device = name;
    if (name.isEmpty())
      return;
    pa_sample_spec spec{PA_SAMPLE_FLOAT32NE, 30, 1};
    meter = pa_stream_new(context, "Wave peak", &spec, nullptr);
    if (!meter)
      return;
    if (!output)
      pa_stream_set_monitor_stream(meter, id);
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
              self->level =
                  qMax(self->level, static_cast<const float *>(buf)[i]);
          pa_stream_drop(s);
        },
        this);
    pa_buffer_attr attr{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX,
                        sizeof(float)};
    pa_stream_connect_record(meter, name.toUtf8(), &attr,
                             pa_stream_flags_t(PA_STREAM_PEAK_DETECT |
                                               PA_STREAM_DONT_MOVE |
                                               PA_STREAM_ADJUST_LATENCY));
  }
  void sync(QString name, const pa_cvolume &vol, bool muted) {
    title->setText(
        title->fontMetrics().elidedText(name, Qt::ElideRight, title->width()));
    title->setToolTip(name);
    if (gain->isSliderDown() || (pending.isValid() && pending.elapsed() < 350))
      return;
    volume = vol;
    int v = qRound(pa_cvolume_max(&vol) * 100.0 / PA_VOLUME_NORM);
    QSignalBlocker block(gain);
    gain->setValue(v);
    value->setText(QString::number(v) + " %");
    mute->setChecked(muted);
    mute->setText(muted ? "Muted" : "Mute");
  }
};

class Mixer : public QWidget {
  pa_mainloop *loop = pa_mainloop_new();
  pa_context *ctx = nullptr;
  QMap<uint32_t, Channel *> outputs, inputs;
  QSet<uint32_t> seen;
  QHBoxLayout *channels = new QHBoxLayout;
  QVBoxLayout *devices = new QVBoxLayout;
  QLabel *status = new QLabel;
  QTimer timer;
  bool busy = false;
  int ticks = 0;
  Channel *get(uint32_t id, bool out) {
    seen.insert(id);
    auto &map = out ? outputs : inputs;
    if (!map.contains(id)) {
      static const QStringList colors = {"#55ddc1", "#72afff", "#c399ff",
                                         "#ffb875", "#ff89ab"};
      auto strip =
          new Channel(ctx, id, out, colors.at(map.size() % colors.size()));
      map.insert(id, strip);
      if (out)
        devices->addWidget(strip);
      else
        channels->addWidget(strip);
    }
    return map[id];
  }
  void prune(QMap<uint32_t, Channel *> &map) {
    for (auto id : map.keys())
      if (!seen.contains(id))
        delete map.take(id);
    seen.clear();
  }
  static void streams(pa_context *, const pa_sink_input_info *i, int end,
                      void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end > 0)
        m->prune(m->inputs);
      m->busy = false;
      m->status->setText(QString("%1 channels    /    %2 outputs")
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
    ch->setToolTip(QString::fromUtf8(i->name));
    auto combo = ch->route;
    if (!combo->view()->isVisible() &&
        (!ch->pending.isValid() || ch->pending.elapsed() > 350)) {
      QSignalBlocker block(combo);
      combo->clear();
      for (auto sink : m->outputs)
        combo->addItem(sink->title->toolTip(), sink->id);
      combo->setCurrentIndex(combo->findData(i->sink));
      combo->setToolTip(combo->currentText());
    }
    auto sink = m->outputs.value(i->sink);
    ch->monitor(sink ? sink->device : QString());
  }
  static void sinks(pa_context *c, const pa_sink_info *i, int end, void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end > 0)
        m->prune(m->outputs);
      m->seen.clear();
      submit(pa_context_get_sink_input_info_list(c, streams, m));
      return;
    }
    auto ch = m->get(i->index, true);
    ch->sync(QString::fromUtf8(i->description), i->volume, i->mute);
    ch->monitor(QString::fromUtf8(i->monitor_source_name));
  }
  void resetAudio() {
    qDeleteAll(inputs);
    inputs.clear();
    qDeleteAll(outputs);
    outputs.clear();
    if (ctx) {
      pa_context_disconnect(ctx);
      pa_context_unref(ctx);
      ctx = nullptr;
    }
    busy = false;
    seen.clear();
  }
  void pump() {
    if (!ctx) {
      ctx = pa_context_new(pa_mainloop_get_api(loop), "qpwgraph Wave");
      pa_context_connect(ctx, nullptr, PA_CONTEXT_NOAUTOSPAWN, nullptr);
    }
    pa_mainloop_iterate(loop, 0, nullptr);
    auto state = pa_context_get_state(ctx);
    if (!PA_CONTEXT_IS_GOOD(state)) {
      resetAudio();
      status->setText("Waiting for pipewire-pulse…");
      timer.start(2000);
      return;
    }
    if (state != PA_CONTEXT_READY)
      return;
    if (timer.interval() != 32)
      timer.start(32);
    if (!busy && ticks++ % 24 == 0) {
      busy = true;
      seen.clear();
      submit(pa_context_get_sink_info_list(ctx, sinks, this));
    }
    auto draw = [](Channel *ch) {
      ch->peak->setValue(
          qBound(0, int(100 + 40 * std::log10(qMax(.001f, ch->level))), 100));
      ch->level *= .74f;
    };
    for (auto ch : inputs)
      draw(ch);
    for (auto ch : outputs)
      draw(ch);
  }
  bool eventFilter(QObject *obj, QEvent *e) override {
    if (obj == parentWidget() && e->type() == QEvent::Resize)
      setGeometry(parentWidget()->rect());
    return false;
  }
  void hideEvent(QHideEvent *) override {
    timer.stop();
    resetAudio();
    ticks = 0;
  }
  void showEvent(QShowEvent *) override {
    raise();
    timer.start(32);
  }

public:
  explicit Mixer(QMainWindow *win) : QWidget(win) {
    setObjectName("wave");
    setAttribute(Qt::WA_StyledBackground);
    setStyleSheet(R"(
 QWidget#wave{background:#12141b}
 #wave QWidget{color:#e5e8f4;font-size:13px}
 #wave QLabel#brand{font-size:21px;font-weight:700}
 #wave QLabel#caption{font-size:11px;font-weight:700;letter-spacing:2px;color:#969db4}
 #wave QFrame#strip{background:#222632;border-radius:10px}
 #wave QPushButton,#wave QComboBox{background:#303647;border:0;border-radius:6px;padding:7px}
 #wave QPushButton:hover,#wave QComboBox:hover{background:#414b63}
 #wave QPushButton:checked{background:#903e55}
 #wave QComboBox QAbstractItemView{background:#252936;selection-background-color:#46557b}
 #wave QScrollArea,#wave QScrollArea>QWidget>QWidget,#wave QScrollArea>QWidget{background:transparent;border:none}
 #wave QSlider::groove:vertical{background:#101219;width:5px;border-radius:2px}
 #wave QSlider::add-page:vertical,#wave QSlider::sub-page:horizontal{background:#698dff}
 #wave QSlider::handle:vertical{background:#eef1fa;height:15px;margin:0 -12px;border-radius:4px}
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
    auto header = new QHBoxLayout;
    auto brand = new QLabel("≋  Wave Mixer");
    brand->setObjectName("brand");
    header->addWidget(brand);
    header->addStretch();
    header->addWidget(status);
    auto graph = new QPushButton("  PipeWire Graph  →  ");
    header->addSpacing(15);
    header->addWidget(graph);
    layout->addLayout(header);
    auto section = [layout](QString text, QBoxLayout *row, int stretch) {
      auto label = new QLabel(text);
      label->setObjectName("caption");
      layout->addWidget(label);
      auto scroll = new QScrollArea;
      auto content = new QWidget;
      row->setContentsMargins(0, 0, 0, 0);
      row->setSpacing(10);
      row->setAlignment(stretch == 2 ? Qt::AlignLeft : Qt::AlignTop);
      content->setLayout(row);
      scroll->setWidget(content);
      scroll->setWidgetResizable(true);
      layout->addWidget(scroll, stretch);
    };
    section("PLAYBACK", channels, 2);
    section("OUTPUTS", devices, 1);
    connect(graph, &QPushButton::clicked, this, &QWidget::hide);
    auto action = win->menuBar()->addAction("Wave Mixer");
    action->setShortcut(QKeySequence("Ctrl+Shift+M"));
    connect(action, &QAction::triggered, this,
            [this] { setVisible(isHidden()); });
    connect(&timer, &QTimer::timeout, this, &Mixer::pump);
    win->installEventFilter(this);
    setGeometry(win->rect());
  }
  ~Mixer() override {
    resetAudio();
    pa_mainloop_free(loop);
  }
};
} // namespace
void installMixer(QMainWindow *win) {
  win->resize(win->size().expandedTo(QSize(1100, 760)));
  new Mixer(win);
}
