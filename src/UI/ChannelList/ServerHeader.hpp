#pragma once

#include <QAbstractButton>

namespace Acheron {
namespace UI {

// the name above the classic channel list. a server's opens its menu
class ServerHeader : public QAbstractButton
{
    Q_OBJECT
public:
    explicit ServerHeader(QWidget *parent = nullptr);

    void setTitle(const QString &title, bool hasMenu);

    [[nodiscard]] QSize sizeHint() const override;
    [[nodiscard]] QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    static constexpr int HorizontalMargin = 12;
    static constexpr int VerticalMargin = 8;
    static constexpr int ArrowSize = 8;
};

} // namespace UI
} // namespace Acheron
