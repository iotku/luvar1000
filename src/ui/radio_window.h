// Finding internet radio stations in the public list of https://www.radio-browser.info.
#pragma once
#include "controller.h"
#include "fuzzy_box.h"

#include <QDialog>
#include <QJsonObject>

#include <atomic>
#include <memory>

class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QTreeWidget;

namespace lv::ui {

struct Station {
    QString id, name, address, homepage, tags, country, language, codec;
    int bitrate = 0, clicks = 0; // kbit/s; of all listeners in the last day
    bool operator==(const Station&) const = default;
};
std::vector<Station> readStations(const QByteArray& json); // leaves out what is not on the web. Throws std::runtime_error
QJsonObject toJson(const Station& station);                // as readStations() reads it
struct StationSearch {
    struct Choice { QString words, value; }; // value: exactly this one, from the service's list
    QString name;
    Choice country, language, tag;
    bool empty() const { return (name + country.words + language.words + tag.words).isEmpty(); } // the most popular
};
QString stationQuery(const StationSearch& search); // the part of the address behind the server

class RadioWindow : public QDialog {
    Q_OBJECT

public:
    explicit RadioWindow(Controller* controller, QWidget* parent = nullptr);
    ~RadioWindow() override;
    static constexpr int kMost = 500; // stations at once

private:
    void search();
    void fill(); // the drop-down lists, unless that was done
    void say(const QString& text, const QString& more = {}); // about the search
    bool onKnown() const;
    void show(QTreeWidget* list, const std::vector<Station>& stations);
    std::vector<Station> chosen() const; // in the visible list
    void ready(); // the buttons, for what is selected
    void play();
    void addToPlaylist();
    void forget();
    void menu(QTreeWidget* list, const QPoint& at);
    void remember(const std::vector<Station>& stations);
    std::vector<Station> known() const;
    void setKnown(const std::vector<Station>& stations);

    Controller* c_;
    QLineEdit* words_;
    FuzzyBox *country_, *language_, *tag_;
    QTabWidget* tabs_;
    QTreeWidget *found_, *known_;
    QLabel* note_;
    QString said_, saidMore_;
    QPushButton *play_, *add_, *remove_;
    QTimer typed_;
    std::shared_ptr<std::atomic<bool>> stop_; // of the search under way
    std::shared_ptr<std::atomic<bool>> closed_ = std::make_shared<std::atomic<bool>>(false);
    QStringList asked_; // lists that are on their way
};

} // namespace lv::ui
