// The name -> target registry used by XML-declared QML panels (issues #3, #87):
// QPointer semantics matter because a destroyed render target has to resolve to
// null instead of dangling on the next frame.
#include <QObject>
#include <QtTest>

#include <memory>

#include "TargetRegistry.h"

class TestTargetRegistry : public QObject
{
    Q_OBJECT

private slots:
    void registeredTargetResolvesByName() const
    {
        TargetRegistry<QObject> registry;
        QObject target;
        registry.registerTarget("panelA", &target);
        QCOMPARE(registry.findTarget("panelA"), &target);
        QVERIFY(registry.findTarget("missing") == nullptr);
    }

    void nullTargetAndEmptyNameAreIgnored() const
    {
        TargetRegistry<QObject> registry;
        QObject target;
        registry.registerTarget("", &target);
        QVERIFY(registry.findTarget("") == nullptr);
        registry.registerTarget("panelA", nullptr);
        QVERIFY(registry.findTarget("panelA") == nullptr);
    }

    void registeringTheSameNameReplacesTheTarget() const
    {
        TargetRegistry<QObject> registry;
        QObject first;
        QObject second;
        registry.registerTarget("panelA", &first);
        registry.registerTarget("panelA", &second);
        QCOMPARE(registry.findTarget("panelA"), &second);
    }

    void unregisterRemovesOnlyTheNamedTarget() const
    {
        TargetRegistry<QObject> registry;
        QObject a;
        QObject b;
        registry.registerTarget("a", &a);
        registry.registerTarget("b", &b);
        registry.unregisterTarget("a");
        QVERIFY(registry.findTarget("a") == nullptr);
        QCOMPARE(registry.findTarget("b"), &b);
        registry.unregisterTarget("not-registered");
        QCOMPARE(registry.findTarget("b"), &b);
    }

    void destroyedTargetResolvesToNull() const
    {
        TargetRegistry<QObject> registry;
        auto target = std::make_unique<QObject>();
        QObject* raw = target.get();
        registry.registerTarget("panelA", raw);
        QCOMPARE(registry.findTarget("panelA"), raw);
        target.reset();
        QVERIFY(registry.findTarget("panelA") == nullptr);
    }
};

QTEST_APPLESS_MAIN(TestTargetRegistry)
#include "test_target_registry.moc"
