// Headless checks for the GUI/render phase handshake used by issue #94.
// The pump is intentionally independent of Qt Quick and Ogre: the integration
// supplies the polish/begin+sync/finish callbacks and the backend supplies
// invoke/post.
#include <QtTest>

#include <functional>

#include "ThreadedFramePump.h"

class TestThreadedFramePump : public QObject
{
    Q_OBJECT

private slots:
    void polishThenBlockingBeginSyncThenPostFinish() const
    {
        QStringList events;
        std::function<void()> finish;
        ThreadedFramePump::Invoke invoke = [&events](const std::function<void()>& fn)
        {
            events.push_back(QStringLiteral("invoke"));
            fn();
            return true;
        };
        ThreadedFramePump::Post post = [&events, &finish](const std::function<void()>& fn)
        {
            events.push_back(QStringLiteral("post"));
            finish = fn;
            return true;
        };

        const ThreadedFramePump pump;
        QVERIFY(pump.run([&events] { events.push_back(QStringLiteral("polish")); },
                         [&events]
                         {
                             events.push_back(QStringLiteral("beginSync"));
                             return true;
                         },
                         [&events] { events.push_back(QStringLiteral("finish")); }, [] {}, invoke, post));

        QCOMPARE(events, QStringList({QStringLiteral("polish"), QStringLiteral("invoke"), QStringLiteral("beginSync"),
                                      QStringLiteral("post")}));
        QVERIFY(finish);
        QVERIFY(!events.contains(QStringLiteral("finish")));
        finish();
        QVERIFY(events.contains(QStringLiteral("finish")));
    }

    void beginFailureDoesNotPostFinish() const
    {
        bool posted = false;
        ThreadedFramePump::Invoke invoke = [](const std::function<void()>& fn)
        {
            fn();
            return true;
        };
        ThreadedFramePump::Post post = [&posted](const std::function<void()>&)
        {
            posted = true;
            return true;
        };

        const ThreadedFramePump pump;
        QVERIFY(!pump.run([] {}, [] { return false; }, [] {}, [&posted] { posted = true; }, invoke, post));
        QVERIFY(!posted);
    }

    void dispatchFailureDoesNotReachBeginOrPost() const
    {
        int calls = 0;
        ThreadedFramePump::Invoke invoke = [](const std::function<void()>&) { return false; };
        ThreadedFramePump::Post post = [&calls](const std::function<void()>&)
        {
            ++calls;
            return true;
        };

        const ThreadedFramePump pump;
        QVERIFY(!pump.run([&calls] { ++calls; },
                          [&calls]
                          {
                              ++calls;
                              return true;
                          },
                          [&calls] { ++calls; }, [&calls] { ++calls; }, invoke, post));
        QCOMPARE(calls, 1); // only polish ran on the caller
    }

    void postFailureIsReported() const
    {
        ThreadedFramePump::Invoke invoke = [](const std::function<void()>& fn)
        {
            fn();
            return true;
        };
        ThreadedFramePump::Post post = [](const std::function<void()>&) { return false; };

        const ThreadedFramePump pump;
        QVERIFY(!pump.run([] {}, [] { return true; }, [] {}, [] {}, invoke, post));
    }

    void postFailureAbortsTheBegunFrameOnTheRenderThread() const
    {
        int finishCalls = 0;
        int abortCalls = 0;
        bool inInvoke = false;
        ThreadedFramePump::Invoke invoke = [&inInvoke](const std::function<void()>& fn)
        {
            inInvoke = true;
            fn();
            inInvoke = false;
            return true;
        };
        ThreadedFramePump::Post post = [](const std::function<void()>&) { return false; };

        const ThreadedFramePump pump;
        QVERIFY(!pump.run([] {}, [] { return true; }, [&finishCalls] { ++finishCalls; },
                          [&abortCalls, &inInvoke]
                          {
                              QVERIFY(inInvoke);
                              ++abortCalls;
                          },
                          invoke, post));
        QCOMPARE(finishCalls, 0);
        QCOMPARE(abortCalls, 1);
    }

    void beginFailureDoesNotAbort() const
    {
        int abortCalls = 0;
        ThreadedFramePump::Invoke invoke = [](const std::function<void()>& fn)
        {
            fn();
            return true;
        };
        ThreadedFramePump::Post post = [](const std::function<void()>&) { return true; };

        const ThreadedFramePump pump;
        QVERIFY(!pump.run([] {}, [] { return false; }, [] {}, [&abortCalls] { ++abortCalls; }, invoke, post));
        QCOMPARE(abortCalls, 0);
    }
};

QTEST_APPLESS_MAIN(TestThreadedFramePump)
#include "test_threaded_frame_pump.moc"
