// A tree or a text that a component describes, inside our own windows, with the worker it needs
#pragma once
#include "bridge/protocol.h"
#include "controller.h"

#include <QPointer>
#include <QTimer>
#include <QWidget>

#include <memory>

class QLabel;

namespace lv::ui {

class DescribedText;

class DescribedPanel : public QWidget {
    Q_OBJECT

public:
    DescribedPanel(Controller* controller, const components::Component& component, const bridge::Described& what, QWidget* parent = nullptr);
    ~DescribedPanel() override;
    const std::string& path() const { return component_.path; }

protected:
    void showEvent(QShowEvent*) override;

private:
    void open();
    void close();
    void say(const QString& text);
    void show(QWidget* w);
    void place(); // tells a text where the track is
    Controller* c_;
    const components::Component component_;
    const bridge::Described what_;
    Controller::HostRef host_;
    std::shared_ptr<int> asked_; // for a worker. What comes for another one is too late
    QPointer<QWidget> view_;
    QPointer<DescribedText> text_;
    QLabel* note_;
    QTimer again_;
};

} // namespace lv::ui
