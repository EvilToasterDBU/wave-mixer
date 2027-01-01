// SPDX-License-Identifier: GPL-2.0-or-later
#include "qpwgraph_pipewire.h"
#include <QtWidgets>
#include <cmath>
#include <pulse/pulseaudio.h>

namespace {
void submit(pa_operation *op) {
  if (op)
    pa_operation_unref(op);
}

struct Channel : QFrame {
  pa_context *context;
  uint32_t id;
  bool output;
  pa_cvolume volume{};
  pa_stream *meter = nullptr;
  QString device;
  QLabel *title = new QLabel, *value = new QLabel;
  QPushButton *mute = new QPushButton("Mute");
  QProgressBar *peak = new QProgressBar;
  QSlider *gain;
  QElapsedTimer pending;
  float level = 0;

  Channel(pa_context *c, uint32_t index, bool sink, QString color)
      : context(c), id(index), output(sink) {
    setObjectName("strip");
    auto box = new QVBoxLayout(this);
    box->setContentsMargins(11, 7, 11, 7);
    box->setSpacing(4);
    setMinimumWidth(output ? 152 : 232);
    title->setTextFormat(Qt::PlainText);
    title->setFixedWidth(output ? 130 : 210);
    title->setStyleSheet("font-weight:600;color:" + color);
    box->addWidget(title);
    gain = new QSlider(Qt::Horizontal);
    gain->setRange(0, 100);
    gain->setMinimumWidth(42);
    auto row = new QHBoxLayout;
    mute->setCheckable(true);
    mute->setFixedSize(26, 21);
    mute->setToolTip("Mute");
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
    value->setText(QString::number(v) + "%");
    mute->setChecked(muted);
    mute->setText(muted ? "×" : "♪");
  }
};

struct Send : QFrame {
  QPushButton *toggle = new QPushButton;
  QSlider *gain = new QSlider(Qt::Horizontal);
  QLabel *value = new QLabel;
  Send() {
    setObjectName("cell");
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
    toggle->setText(active                                ? "✓  Linked"
                    : state == qpwgraph_pipewire::Partial ? "Complete"
                    : toggle->isEnabled()                 ? "+  Add"
                                                          : "—");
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
  using Pair = QPair<uint, uint>;
  QMap<Pair, Send *> routes;
  bool dirty = true;
  void refreshRoutes() {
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
          auto label = in->title->toolTip() + " → " + out->title->toolTip();
          b->setToolTip(label);
          b->gain->setAccessibleName(label);
          b->toggle->setAccessibleName(label + " link");
          connect(b->gain, &QSlider::valueChanged, this, [this, key, b](int v) {
            if (!pw->setRouteVolume(key.first, key.second, v)) {
              status->setText("Could not adjust route · check PipeWire Graph");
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
            if (result != (on ? qpwgraph_pipewire::On : qpwgraph_pipewire::Off))
              status->setText("Route incomplete · check PipeWire Graph");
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
      dirty = true;
    }
    return map[id];
  }
  void prune(QMap<uint32_t, Channel *> &map) {
    for (auto id : map.keys())
      if (!seen.contains(id)) {
        dirty = true;
        delete map.take(id);
      }
    seen.clear();
  }
  static void streams(pa_context *, const pa_sink_input_info *i, int end,
                      void *data) {
    auto m = static_cast<Mixer *>(data);
    if (end) {
      if (end > 0)
        m->prune(m->inputs);
      m->refreshRoutes();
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
    auto mixer = menus->addMenu(tr("&Mixer"));
    mixer->addAction(win->findChild<QAction *>("graphOptionsAction"));
    mixer->addAction(tr("Minimize"), win, &QWidget::showMinimized);
    mixer->addSeparator();
    mixer->addAction(win->findChild<QAction *>("graphQuitAction"));
    auto view = menus->addMenu(tr("&View"));
    view->addAction(tr("PipeWire Graph"), this, &QWidget::hide);
    view->addAction(win->findChild<QAction *>("viewFullscreenAction"));
    auto help = menus->addMenu(tr("&Help"));
    help->addAction(tr("Project and releases"), this, [] {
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
    auto graph = new QPushButton("  PipeWire Graph  →  ");
    header->addSpacing(15);
    header->addWidget(graph);
    layout->addLayout(header);
    graph->setMinimumHeight(32);
    auto scroll = new QScrollArea;
    auto content = new QWidget;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setSpacing(7);
    grid->setAlignment(Qt::AlignTop);
    auto corner = new QLabel("INPUT CHANNELS     →     OUTPUTS");
    corner->setObjectName("caption");
    corner->setAlignment(Qt::AlignCenter);
    grid->addWidget(corner, 0, 0);
    content->setLayout(grid);
    scroll->setWidget(content);
    scroll->setWidgetResizable(true);
    layout->addWidget(scroll, 1);
    auto hint =
        new QLabel("＋  Add output      ✓  Disconnect this output      ·      "
                   "0% silences one route · Quitting resets nonzero routes to "
                   "100%");
    hint->setStyleSheet("color:#a1abc1");
    layout->addWidget(hint);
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
void installMixer(QMainWindow *win, qpwgraph_pipewire *pw) {
  win->resize(win->size().expandedTo(QSize(1280, 850)));
  new Mixer(win, pw);
}
