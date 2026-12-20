#include "UI/Dialogs/BasePopup.hpp"

#include <QApplication>
#include <QBackingStore>
#include <QScrollArea>
#include <QScrollBar>
#include <QTest>
#include <QVBoxLayout>

#include <cstring>

using Acheron::UI::BasePopup;

namespace {

class ScrollingPopup : public BasePopup
{
public:
    ScrollingPopup()
    {
        auto *layout = new QVBoxLayout(getContainer());
        scroll = new QScrollArea(getContainer());
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setMinimumHeight(420);

        // stripes rather than text so a stale row shows without fonts
        auto *stripes = new QWidget(scroll);
        auto *stripesLayout = new QVBoxLayout(stripes);
        stripesLayout->setSpacing(0);
        for (int i = 0; i < 60; ++i) {
            auto *stripe = new QWidget(stripes);
            stripe->setFixedHeight(13);
            stripe->setAutoFillBackground(true);
            QPalette palette = stripe->palette();
            palette.setColor(QPalette::Window, i % 2 ? Qt::darkCyan : Qt::white);
            stripe->setPalette(palette);
            stripesLayout->addWidget(stripe);
        }
        scroll->setWidget(stripes);
        layout->addWidget(scroll);
    }

    QScrollArea *scroll;
};

QImage painted(QWidget *window)
{
    QPaintDevice *device = window->backingStore()->paintDevice();
    return device->devType() == QInternal::Image ? static_cast<QImage *>(device)->copy() : QImage();
}

int firstDifferentRow(const QImage &a, const QImage &b)
{
    for (int y = 0; y < a.height(); ++y)
        if (memcmp(a.constScanLine(y), b.constScanLine(y), a.bytesPerLine()) != 0)
            return y;
    return -1;
}

} // namespace

class TestBasePopup : public QObject
{
    Q_OBJECT
private slots:
    void scrollingPaintsWhatAFullRepaintWould();
};

// the drop shadow once sat on the container, and at 125% scrolling it left a stale pixel row behind (#194)
void TestBasePopup::scrollingPaintsWhatAFullRepaintWould()
{
#if QT_VERSION < QT_VERSION_CHECK(6, 0, 0)
    QSKIP("qt 5 rounds the scale to a whole number, and forced to 1.25 it leaves stale rows of its own");
#endif
    for (int height = 600; height < 608; ++height) {
        ScrollingPopup popup;
        popup.resize(560, height);
        popup.show();
        QVERIFY(QTest::qWaitForWindowExposed(&popup));
        if (popup.devicePixelRatioF() == int(popup.devicePixelRatioF()))
            QSKIP("needs a fractional scale");

        QScrollBar *bar = popup.scroll->verticalScrollBar();
        for (const int step : { 60, -60 }) {
            while (bar->value() != (step > 0 ? bar->maximum() : 0)) {
                bar->setValue(bar->value() + step);
                QTest::qWait(20);
                const QImage scrolled = painted(&popup);
                popup.repaint();
                const QImage repainted = painted(&popup);
                QCOMPARE(scrolled.size(), repainted.size());
                const int stale = firstDifferentRow(scrolled, repainted);
                QVERIFY2(stale < 0, qPrintable(QStringLiteral("pixel row %1 is stale at height %2 after scrolling to %3").arg(stale).arg(height).arg(bar->value())));
            }
        }
    }
}

int main(int argc, char **argv)
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    qputenv("QT_SCALE_FACTOR", "1.25");

    QApplication app(argc, argv);
    TestBasePopup test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_BasePopup.moc"
