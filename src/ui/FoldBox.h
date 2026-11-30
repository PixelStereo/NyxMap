#pragma once

#include <QGroupBox>

// A titled group whose contents fold away, as the filter cards of MpOsc do: a click on its title row, or on the chevron at
// its right, shows or hides them. The fold is kept per title, and `foldedByDefault` holds until the user folds or unfolds it.
class FoldBox : public QGroupBox
{
public:
    explicit FoldBox(const QString &title, bool foldedByDefault = false, QWidget *parent = nullptr);

    bool folded() const { return m_folded; }
    void setFolded(bool folded);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;

private:
    int headerHeight() const; // the title row: the contents start below it
    QRect labelRect() const;
    bool m_folded = false;
};
