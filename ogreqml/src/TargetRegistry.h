#pragma once

#include <QObject>
#include <QPointer>

#include <map>
#include <string>

/// Name -> target registry used by XML-declared QML panels (issues #3/#87).
/// QPointer, not a raw pointer: elements resolve through this map every frame,
/// and a destroyed target must resolve to null rather than dangle. Accessed only
/// from the main thread, like everything else in the component.
template <typename Target> class TargetRegistry
{
public:
    void registerTarget(const std::string& name, Target* target)
    {
        if (name.empty() || !target)
            return;
        mTargets[name] = target;
    }

    void unregisterTarget(const std::string& name)
    {
        mTargets.erase(name);
    }

    Target* findTarget(const std::string& name) const
    {
        const auto it = mTargets.find(name);
        return it == mTargets.end() ? nullptr : it->second.data();
    }

private:
    std::map<std::string, QPointer<Target>, std::less<>> mTargets;
};
