// Text that a component describes and that goes with what plays, such as lyrics, see native/component/luvar_ui.h
#pragma once
#include "described_view.h"

#include <QElapsedTimer>
#include <QTimer>
#include <QWidget>

#include <functional>
#include <memory>

class QLabel;
class QPushButton;

namespace lv::ui {

class DescribedText : public QWidget {
    Q_OBJECT

public:
    explicit DescribedText(std::unique_ptr<DescribedView> view, QWidget* parent = nullptr);
    ~DescribedText() override;
    // Where the track is, which marks the line that is due. running: it goes on by itself from there, so that this is only needed once it
    // starts, stops or jumps, and now and then. Below 0: nothing is played
    void setPosition(double seconds, bool running);
    int due() const; // the first line that is marked, or -1
    bool follows() const; // and not where the user has scrolled to

protected:
    void changeEvent(QEvent* event) override;

signals:
    void seekWanted(double seconds);     // a line was clicked
    void closed(const QString& problem); // by the component, or as its worker ended. It says so here, too
    void againWanted();                  // the user wants another try after that

private:
    class Lines;
    double now() const;
    void mark(); // the line that is due, and waits for the next one
    const std::unique_ptr<DescribedView> view_;
    Lines* lines_;
    QLabel* note_;
    QPushButton* again_;
    DescribedMenu* menu_;
    double position_ = -1;
    bool running_ = false;
    QElapsedTimer since_; // when it was there
    QTimer next_;
};

} // namespace lv::ui
