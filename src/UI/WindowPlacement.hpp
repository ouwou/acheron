#pragma once

class QWidget;

namespace Acheron {
namespace UI {
namespace WindowPlacement {

void cover(QWidget *window, const QWidget *anchorWindow);
void centerOver(QWidget *window, const QWidget *anchorWindow);

} // namespace WindowPlacement
} // namespace UI
} // namespace Acheron
