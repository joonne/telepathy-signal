#include <QtTest>

#include <TelepathyQt/Constants>

#include "owntyping.h"

class TestOwnTyping : public QObject
{
    Q_OBJECT

private Q_SLOTS:
    void init()
    {
        m_sent.clear();
        m_now = 1000000;
    }

    void composingStartsAndAnythingElseStops()
    {
        OwnTyping typing = make();

        typing.set(Tp::ChannelChatStateComposing);
        typing.set(Tp::ChannelChatStatePaused);

        QCOMPARE(m_sent, (QList<bool>{true, false}));
    }

    // Signal's apps take typing as over 15 s after the last "started": while
    // the client keeps composing, it is told again every 10 s, not more.
    void composingIsRepeatedEveryTenSeconds()
    {
        OwnTyping typing = make();

        typing.set(Tp::ChannelChatStateComposing);
        m_now += 9999;
        typing.set(Tp::ChannelChatStateComposing);
        m_now += 1;
        typing.set(Tp::ChannelChatStateComposing);

        QCOMPARE(m_sent, (QList<bool>{true, true}));
    }

    void notTypingTellsNothing()
    {
        OwnTyping typing = make();

        typing.set(Tp::ChannelChatStateActive);
        typing.set(Tp::ChannelChatStateInactive);

        QVERIFY(m_sent.isEmpty());
    }

private:
    OwnTyping make()
    {
        return OwnTyping([this](bool started) { m_sent << started; }, [this] { return m_now; });
    }

    QList<bool> m_sent;
    qint64 m_now = 0;
};

QTEST_GUILESS_MAIN(TestOwnTyping)
#include "tst_owntyping.moc"
