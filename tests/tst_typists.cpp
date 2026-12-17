#include <QtTest>

#include "typists.h"

class TestTypists : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init() { m_changes.clear(); }

    void startingAndStoppingAreTold()
    {
        Typists typists(changed(), 10000);

        typists.typing(7, true);
        typists.typing(7, false);

        QCOMPARE(m_changes, (QList<QPair<uint, bool>>{{7, true}, {7, false}}));
    }

    // Signal clients repeat "started" while the user types.
    void typingOnIsToldOnce()
    {
        Typists typists(changed(), 10000);

        typists.typing(7, true);
        typists.typing(7, true);
        typists.typing(8, false);

        QCOMPARE(m_changes, (QList<QPair<uint, bool>>{{7, true}}));
    }

    // A peer whose phone went away never says they stopped.
    void typingEndsWhenNotRepeated()
    {
        Typists typists(changed(), 50);

        typists.typing(7, true);

        QTRY_COMPARE(m_changes, (QList<QPair<uint, bool>>{{7, true}, {7, false}}));
    }

    void repeatingKeepsTypingOn()
    {
        Typists typists(changed(), 300);

        typists.typing(7, true);
        QTest::qWait(200);
        typists.typing(7, true);
        QTest::qWait(200);

        QCOMPARE(m_changes, (QList<QPair<uint, bool>>{{7, true}}));
        QTRY_COMPARE(m_changes.size(), 2);
    }

private:
    Typists::Changed changed()
    {
        return [this](uint contact, bool typing) { m_changes << qMakePair(contact, typing); };
    }

    QList<QPair<uint, bool>> m_changes;
};

QTEST_GUILESS_MAIN(TestTypists)
#include "tst_typists.moc"
