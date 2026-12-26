// Pump page for Cachy Pulse. Talks to the pump-control service; never touches hardware.
#include "../../plugin.h"
#include "../../theme.h"
#include <QLocalSocket>
#include <cmath>
#include <functional>

// The installed service, or one started by hand.
static QString socketPath() {
    QString chosen = qEnvironmentVariable("PUMP_SOCKET"), service = "/run/pump-control/socket";
    if (!chosen.isEmpty()) return chosen;
    return QFile::exists(service) ? service : QString("/run/pump-control.sock");
}

static QLabel *named(const QString &text, const char *name) {
    auto *l = new QLabel(text);
    l->setObjectName(name);
    return l;
}

class CurveEditor : public QWidget {
public:
    QVector<QPointF> points;
    double temperature = NAN;
    int minimum = 30;
    int dragging = -1;
    std::function<void()> changed;

    CurveEditor() {
        setMinimumSize(460, 220);
        setAccessibleName("Pump speed by CPU temperature");
    }

protected:
    static constexpr double T0 = 20, T1 = 95;
    QRectF area() const { return QRectF(rect()).adjusted(44, 10, -14, -26); }
    QPointF toScreen(QPointF p) const {
        QRectF a = area();
        return {a.left() + (p.x() - T0) / (T1 - T0) * a.width(), a.bottom() - p.y() / 100 * a.height()};
    }
    void paintEvent(QPaintEvent *) override {
        QPainter g(this);
        g.setRenderHint(QPainter::Antialiasing);
        QRectF a = area();
        const QColor text = isEnabled() ? ui::ink2 : ui::ink3, grid = ui::grid;
        const QColor line = isEnabled() ? ui::accent : ui::ink3;
        for (int d = 0; d <= 100; d += 25) {
            double y = toScreen({T0, double(d)}).y();
            g.setPen(grid);
            g.drawLine(QPointF(a.left(), y), QPointF(a.right(), y));
            g.setPen(text);
            g.drawText(QRectF(0, y - 10, 38, 20), Qt::AlignRight | Qt::AlignVCenter, QString("%1 %").arg(d));
        }
        for (int t = 20; t <= 90; t += 10) {
            double x = toScreen({double(t), 0}).x();
            g.setPen(grid);
            g.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
            g.setPen(text);
            g.drawText(QRectF(x - 25, a.bottom() + 4, 50, 20), Qt::AlignCenter, QString("%1 °C").arg(t));
        }
        if (points.isEmpty()) return;
        QPolygonF path;
        path << toScreen({T0, points.first().y()});
        for (QPointF p : points) path << toScreen(p);
        path << toScreen({T1, points.last().y()});
        g.setPen(QPen(line, 2));
        g.drawPolyline(path);
        g.setBrush(line);
        for (QPointF p : points) g.drawEllipse(toScreen(p), 6, 6);
        if (!std::isnan(temperature)) {
            double x = toScreen({qBound(T0, temperature, T1), 0}).x();
            g.setPen(QPen(text, 1, Qt::DashLine));
            g.drawLine(QPointF(x, a.top()), QPointF(x, a.bottom()));
        }
    }
    void mousePressEvent(QMouseEvent *e) override {
        for (int i = 0; i < points.size(); i++)
            if (QLineF(toScreen(points[i]), e->position()).length() < 14) dragging = i;
    }
    void mouseMoveEvent(QMouseEvent *e) override {
        if (dragging < 0) return;
        QRectF a = area();
        int i = dragging;
        double t = std::round(T0 + (e->position().x() - a.left()) / a.width() * (T1 - T0));
        double d = std::round((a.bottom() - e->position().y()) / a.height() * 100);
        double tLow = i ? points[i - 1].x() + 1 : T0, dLow = i ? points[i - 1].y() : minimum;
        bool last = i == points.size() - 1;
        double tHigh = last ? T1 : points[i + 1].x() - 1, dHigh = last ? 100 : points[i + 1].y();
        points[i] = {qBound(tLow, t, tHigh), qBound(dLow, d, dHigh)};
        setToolTip(QString("%1 °C: %2 %").arg(points[i].x()).arg(points[i].y()));
        update();
    }
    void mouseReleaseEvent(QMouseEvent *) override {
        if (dragging < 0) return;
        dragging = -1;
        if (changed) changed();
    }
};

class PumpPage : public QWidget {
    QComboBox *header = new QComboBox;
    QLabel *rpm = new QLabel("–"), *temp = new QLabel("–"), *duty = new QLabel("–");
    QLabel *message = new QLabel, *value = new QLabel;
    QRadioButton *automatic = new QRadioButton("BIOS control");
    QRadioButton *fixed = new QRadioButton("Fixed speed");
    QRadioButton *curved = new QRadioButton("Follow CPU temperature");
    QSlider *slider = new QSlider(Qt::Horizontal);
    CurveEditor *curve = new CurveEditor;
    QTimer send;
    QList<QWidget *> controls;
    int pending = 0;   // settings sent but not yet answered

    static QWidget *reading(const QString &name, QLabel *number) {
        auto *box = new QWidget;
        auto *v = new QVBoxLayout(box);
        v->setContentsMargins(0, 0, 0, 0);
        number->setObjectName("hero");
        v->addWidget(named(name, "dim"));
        v->addWidget(number);
        return box;
    }

    void request(const QJsonObject &body) {
        bool setting = body["cmd"] == "set";
        if (setting) pending++;
        auto *s = new QLocalSocket(this);
        auto finish = [=, this](const QByteArray &line) {
            if (s->property("done").toBool()) return;
            s->setProperty("done", true);
            if (setting) pending--;
            s->deleteLater();
            if (line.isEmpty()) offline();
            else apply(QJsonDocument::fromJson(line).object());
        };
        connect(s, &QLocalSocket::connected, s, [=] {
            s->write(QJsonDocument(body).toJson(QJsonDocument::Compact) + "\n");
        });
        connect(s, &QLocalSocket::readyRead, s, [=] { if (s->canReadLine()) finish(s->readLine()); });
        connect(s, &QLocalSocket::errorOccurred, s, [=] { finish(s->canReadLine() ? s->readLine() : QByteArray()); });
        QTimer::singleShot(4000, s, [=] { finish({}); });
        s->connectToServer(socketPath());
    }

    void enable(bool on) { for (QWidget *w : controls) w->setEnabled(on); }

    void offline() {
        enable(false);
        for (QLabel *l : {rpm, temp, duty}) l->setText("–");
        message->setText("The pump-control service is not answering. Check it with: systemctl status pump-control");
    }

    void apply(const QJsonObject &s) {
        if (s.contains("refused")) {
            message->setText("Not applied: " + s["refused"].toString());
            return;
        }
        QString error = s["error"].toString();
        enable(error.isEmpty());
        QJsonObject config = s["config"].toObject();
        int chosen = config["channel"].toInt();
        temp->setText(s["temperature"].isDouble() ? QString::number(s["temperature"].toDouble(), 'f', 1) + " °C" : "–");
        curve->temperature = s["temperature"].toDouble(NAN);
        curve->update();
        QString note = !error.isEmpty() ? "Error: " + error : s["notice"].toString();
        rpm->setText("–");
        duty->setText("–");
        QJsonArray channels = s["channels"].toArray();
        QSignalBlocker blockHeader(header);
        if (header->count() != channels.size() && !channels.isEmpty()) {
            header->clear();
            for (const QJsonValue &c : channels) header->addItem("", c["channel"].toInt());
        }
        for (int i = 0; i < channels.size(); i++) {
            QJsonValue c = channels[i];
            header->setItemText(i, QString("%1 (%2 RPM)").arg(c["label"].toString()).arg(c["rpm"].toInt()));
            if (c["channel"].toInt() != chosen) continue;
            rpm->setText(QString("%1 RPM").arg(c["rpm"].toInt()));
            duty->setText(QString("%1 %").arg(c["duty"].toInt()));
            if (note.isEmpty() && c["rpm"].toInt() == 0)
                note = "This header reports 0 RPM. The pump may be plugged into another header.";
        }
        message->setText(note);
        // Leave the controls alone while the user is changing them.
        if (pending || send.isActive() || slider->isSliderDown() || curve->dragging >= 0 || config.isEmpty()) return;
        if (!header->view()->isVisible()) header->setCurrentIndex(header->findData(chosen));
        QString mode = config["mode"].toString();
        (mode == "fixed" ? fixed : mode == "curve" ? curved : automatic)->setChecked(true);
        QSignalBlocker blockSlider(slider);
        slider->setMinimum(s["min_duty"].toInt(30));
        curve->minimum = slider->minimum();
        slider->setValue(config["duty"].toInt());
        value->setText(QString("%1 %").arg(slider->value()));
        curve->points.clear();
        for (const QJsonValue &p : config["curve"].toArray()) curve->points << QPointF(p[0].toDouble(), p[1].toDouble());
        showMode();
    }

    void showMode() {
        slider->setEnabled(fixed->isChecked() && fixed->isEnabled());
        value->setEnabled(slider->isEnabled());
        curve->setEnabled(curved->isChecked() && curved->isEnabled());
    }

    void push() {
        QJsonArray points;
        for (QPointF p : curve->points) points << QJsonArray{p.x(), p.y()};
        request({{"cmd", "set"}, {"channel", header->currentData().toInt()},
                 {"mode", fixed->isChecked() ? "fixed" : curved->isChecked() ? "curve" : "auto"},
                 {"duty", slider->value()}, {"curve", points}});
    }

    static QFrame *card(const QString &title, QVBoxLayout *&body) {
        auto *f = new QFrame;
        f->setObjectName("card");
        body = new QVBoxLayout(f);
        body->setContentsMargins(16, 12, 16, 14);
        body->setSpacing(10);
        body->addWidget(named(title, "cardTitle"));
        return f;
    }

protected:
    void showEvent(QShowEvent *) override { request({{"cmd", "status"}}); }

public:
    PumpPage() {
        setObjectName("page");
        // Fusion's own radio marks and slider handle vanish on the dark card.
        setStyleSheet("QRadioButton::indicator {width:12px;height:12px;border-radius:7px;border:1px solid #6b7789;background:#171d28;}"
                      "QRadioButton::indicator:hover {border-color:#55dec7;}"
                      "QRadioButton::indicator:checked {border:4px solid #55dec7;width:6px;height:6px;background:#0d1219;}"
                      "QSlider::groove:horizontal {height:4px;border-radius:2px;background:#242d3a;}"
                      "QSlider::sub-page:horizontal {border-radius:2px;background:#55dec7;}"
                      "QSlider::handle:horizontal {width:14px;margin:-5px 0;border-radius:7px;background:#55dec7;}"
                      "QSlider::sub-page:horizontal:disabled, QSlider::handle:horizontal:disabled {background:#3d4859;}"
                      "QLabel:disabled, QRadioButton:disabled {color:#6b7789;}");
        auto *outer = new QVBoxLayout(this);
        outer->setContentsMargins(0, 0, 0, 0);
        outer->setSpacing(12);
        QVBoxLayout *v;
        outer->addWidget(card("Now", v));
        auto *readings = new QHBoxLayout;
        readings->addWidget(reading("Speed", rpm), 1);
        readings->addWidget(reading("Drive", duty), 1);
        readings->addWidget(reading("CPU", temp), 1);
        v->addLayout(readings);
        message->setWordWrap(true);
        message->setTextFormat(Qt::PlainText);
        message->setStyleSheet("color:" + ui::hex(ui::warning));
        message->setMinimumHeight(message->fontMetrics().height() + 4);
        v->addWidget(message);

        outer->addWidget(card("Control", v), 1);
        auto *top = new QHBoxLayout;
        auto *label = new QLabel("&Header");
        label->setBuddy(header);
        top->addWidget(label);
        top->addWidget(header);
        top->addStretch();
        header->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        v->addLayout(top);
        v->addWidget(automatic);
        v->addWidget(fixed);
        auto *row = new QHBoxLayout;
        row->setContentsMargins(24, 0, 0, 0);
        slider->setRange(30, 100);
        slider->setAccessibleName("Fixed speed");
        value->setMinimumWidth(value->fontMetrics().horizontalAdvance("100 %") + 4);
        row->addWidget(slider, 1);
        row->addWidget(value);
        v->addLayout(row);
        v->addWidget(curved);
        v->addWidget(curve, 1);
        auto *note = named("On an all-in-one cooler with a single cable, this also sets the radiator fans. "
                           "The service goes to 100 % by itself if the CPU reaches 92 °C.", "dim");
        note->setWordWrap(true);
        v->addWidget(note);
        controls = {header, automatic, fixed, curved, slider, value, curve};
        enable(false);

        send.setSingleShot(true);
        send.setInterval(200);
        connect(&send, &QTimer::timeout, this, [this] { push(); });
        connect(header, &QComboBox::activated, this, [this] { send.start(); });
        for (QRadioButton *b : {automatic, fixed, curved})
            connect(b, &QRadioButton::clicked, this, [this] { showMode(); send.start(); });
        connect(slider, &QSlider::valueChanged, this, [this](int n) {
            value->setText(QString("%1 %").arg(n));
            send.start();
        });
        curve->changed = [this] { send.start(); };
        auto *poll = new QTimer(this);
        connect(poll, &QTimer::timeout, this, [this] { if (isVisible()) request({{"cmd", "status"}}); });
        poll->start(1000);
    }
};

static const char unit[] = "/etc/systemd/system/pump-control.service";

static QString problem() {
    if (!QFile::exists(unit))
        return QFile::exists(socketPath()) ? "Started by hand. Set it up to have it start with the PC." : "Not set up yet. The BIOS controls the pump.";
    QFile installed("/usr/local/bin/pump-control"), ours(pluginFolder("pump") + "/pump-control");
    if (!QFile::exists("/run/pump-control/socket"))
        return "The service is not running. See: systemctl status pump-control";
    if (ours.open(QIODevice::ReadOnly) && (!installed.open(QIODevice::ReadOnly) || installed.readAll() != ours.readAll()))
        return "The service is from another version of Cachy Pulse. Set it up again to update it.";
    return {};
}

static const PulsePlugin plugin = {
    PULSE_PLUGIN_VERSION, "pump", "Pump",
    "Sets the speed of the CPU cooler's pump header, fixed or by CPU temperature. For MSI boards with a Nuvoton NCT6687D "
    "fan controller, such as the MAG X670E TOMAHAWK WIFI. Setup installs the nct6687 driver if it is missing and a small "
    "background service, and asks for an administrator password.",
    [] { return QFile::exists(socketPath()) || QFile::exists(unit); }, problem,
    []() -> QWidget * { return new PumpPage; }};

extern "C" Q_DECL_EXPORT const PulsePlugin *cachy_pulse_plugin() { return &plugin; }
