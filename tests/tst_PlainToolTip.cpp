#include "UI/PlainToolTip.hpp"

#include <QGuiApplication>
#include <QTest>
#include <QTextDocument>

using Acheron::UI::plainToolTip;

class TestPlainToolTip : public QObject
{
    Q_OBJECT
private slots:
    void showsHtmlAsItWasTyped_data();
    void showsHtmlAsItWasTyped();
    void staysEmptyWithoutText();
};

void TestPlainToolTip::showsHtmlAsItWasTyped_data()
{
    QTest::addColumn<QString>("text");
    QTest::newRow("image") << "<img src=\"//example.com/share/picture.png\">";
    QTest::newRow("hidden address") << "<b>somewhere</b><!-- (https://example.com)";
    QTest::newRow("entity") << "a &amp; b";
    QTest::newRow("plain") << "plain";
}

void TestPlainToolTip::showsHtmlAsItWasTyped()
{
    QFETCH(QString, text);
    QTextDocument shown;
    shown.setHtml(plainToolTip(text));
    QCOMPARE(shown.toPlainText(), text);
}

void TestPlainToolTip::staysEmptyWithoutText()
{
    QVERIFY(plainToolTip({}).isEmpty());
}

int main(int argc, char **argv)
{
    if (!qEnvironmentVariableIsSet("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QGuiApplication app(argc, argv);
    TestPlainToolTip test;
    return QTest::qExec(&test, argc, argv);
}

#include "tst_PlainToolTip.moc"
