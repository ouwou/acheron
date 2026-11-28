#pragma once

#include <QWidget>

namespace Acheron {
namespace UI {

// which build this is, for bug reports
class AboutPage : public QWidget
{
    Q_OBJECT
public:
    explicit AboutPage(QWidget *parent = nullptr);
};

} // namespace UI
} // namespace Acheron
