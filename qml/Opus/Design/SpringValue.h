// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "opus/core/Spring.h"

#include <QtCore/QObject>
#include <QtQml/QQmlParserStatus>
#include <QtQml/qqmlregistration.h>

namespace opus::design {

class SpringTicker;

/// A scalar that follows `target` with spring physics (DESIGN_SYSTEM §7). Retargeting keeps the
/// current velocity, so interrupted motion never jumps. Bind a visual property to `value`.
/// Use the `Spring` QML wrapper, which takes a `Motion` preset, rather than this type directly.
/// [thread: ui]
class SpringValue
    : public QObject
    , public QQmlParserStatus {
    Q_OBJECT
    Q_INTERFACES(QQmlParserStatus)
    QML_ELEMENT

    Q_PROPERTY(double target READ target WRITE setTarget NOTIFY targetChanged)
    Q_PROPERTY(double value READ value NOTIFY valueChanged)
    Q_PROPERTY(double velocity READ velocity NOTIFY valueChanged)
    Q_PROPERTY(double response READ response WRITE setResponse NOTIFY parametersChanged)
    Q_PROPERTY(double dampingRatio READ dampingRatio WRITE setDampingRatio NOTIFY parametersChanged)
    Q_PROPERTY(bool animated READ animated WRITE setAnimated NOTIFY animatedChanged)
    Q_PROPERTY(bool running READ running NOTIFY runningChanged)

public:
    explicit SpringValue(QObject* parent = nullptr);
    ~SpringValue() override;

    [[nodiscard]] double target() const { return m_target; }
    void setTarget(double target);

    [[nodiscard]] double value() const { return m_state.position; }
    [[nodiscard]] double velocity() const { return m_state.velocity; }

    [[nodiscard]] double response() const { return m_params.response; }
    void setResponse(double response);

    [[nodiscard]] double dampingRatio() const { return m_params.dampingRatio; }
    void setDampingRatio(double dampingRatio);

    /// When false (reduced motion), `value` jumps straight to `target`.
    [[nodiscard]] bool animated() const { return m_animated; }
    void setAnimated(bool animated);

    [[nodiscard]] bool running() const;

    /// Moves value and target to `position` immediately, with zero velocity.
    Q_INVOKABLE void snap(double position);

    void classBegin() override {}
    void componentComplete() override;

signals:
    void targetChanged();
    void valueChanged();
    void parametersChanged();
    void animatedChanged();
    void runningChanged();

private:
    friend class SpringTicker;
    void advance(double dt);
    void startIfNeeded();
    void stop();

    core::SpringParams m_params{core::springs::kSmooth};
    core::SpringCoefficients m_coefficients{core::coefficientsFor(core::springs::kSmooth)};
    core::SpringState m_state;
    double m_target = 0.0;
    bool m_animated = true;
    bool m_complete = false;
    SpringTicker* m_ticker = nullptr;
};

} // namespace opus::design
