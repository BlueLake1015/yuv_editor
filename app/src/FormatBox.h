#pragma once

#include <XvPixel/XvFormat.h>

#include <QComboBox>

// Choice of a YUV format by typing any part of its name: "nv12", "10 bit", "4:2:2 packed".
class FormatBox : public QComboBox {
    Q_OBJECT

public:
    // With the first entry "As source", which is nullptr
    explicit FormatBox(bool withSame, QWidget *parent = nullptr);
    void setSource(const xv::XvFormat *format); // for the text of that entry
    const xv::XvFormat *format() const;
    void setFormat(const xv::XvFormat *format);
    bool isFullRange() const { return m_fullRange; } // the user has typed a name such as yuvj420p

signals:
    void formatChanged();
    void finished(); // the user has chosen or pressed Enter

private:
    void restoreText();
    bool m_withSame;
    int m_chosen = 0;
    bool m_fullRange = false;
};
