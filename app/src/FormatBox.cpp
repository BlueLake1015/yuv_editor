#include "FormatBox.h"

#include "Theme.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QLineEdit>
#include <QStandardItemModel>

using namespace xv;

FormatBox::FormatBox(bool withSame, QWidget *parent) : QComboBox(parent), m_withSame(withSame)
{
    setEditable(true);
    setInsertPolicy(NoInsert);
    setMaxVisibleItems(24);
    setMinimumContentsLength(18);
    setSizeAdjustPolicy(AdjustToMinimumContentsLengthWithIcon);
    auto *model = new QStandardItemModel(this);
    if (withSame)
        model->appendRow(new QStandardItem(tr("As source")));
    // The table is ordered by the kind of storage; the list by chroma sampling
    std::vector<std::string> groups;
    for (const XvFormat &f : xvFormats())
        if (std::find(groups.begin(), groups.end(), f.group) == groups.end())
            groups.push_back(f.group);
    for (const std::string &group : groups) {
        auto *header = new QStandardItem(QString::fromStdString(group));
        header->setFlags(Qt::NoItemFlags);
        header->setForeground(Theme::accent);
        QFont bold = font();
        bold.setBold(true);
        header->setFont(bold);
        model->appendRow(header);
        for (const XvFormat &f : xvFormats())
            if (f.group == group) {
                auto *item = new QStandardItem(QStringLiteral("%1  -  %2").arg(QString::fromStdString(f.id), QString::fromStdString(f.name)));
                item->setData(QVariant::fromValue(quintptr(&f)), Qt::UserRole);
                QStringList names;
                for (const std::string &a : f.aliases)
                    names << QString::fromStdString(a).toUpper();
                if (!names.isEmpty())
                    item->setToolTip(tr("Also called %1").arg(names.join(QStringLiteral(", "))));
                model->appendRow(item);
            }
    }
    setModel(model);
    view()->setMinimumWidth(430);

    auto *completer = new QCompleter(model, this);
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->popup()->setMinimumWidth(430);
    setCompleter(completer);
    connect(this, &QComboBox::activated, this, [this](int index) {
        if (index >= 0 && (this->model()->index(index, 0).flags() & Qt::ItemIsEnabled) && (index != m_chosen || m_fullRange)) {
            m_chosen = index;
            m_fullRange = false;
            emit formatChanged();
        }
        restoreText();
        emit finished();
    });
    connect(lineEdit(), &QLineEdit::returnPressed, this, &FormatBox::finished);
    connect(lineEdit(), &QLineEdit::editingFinished, this, [this] { // a name that was typed completely, also an alias
        const std::string typed = lineEdit()->text().trimmed().toStdString();
        if (const XvFormat *f = xvFindFormat(typed); f && (f != format() || xvMeansFullRange(typed) != m_fullRange)) {
            setFormat(f);
            m_fullRange = xvMeansFullRange(typed);
            emit formatChanged();
        }
        restoreText();
    });
    setCurrentIndex(withSame ? 0 : 1);
    m_chosen = currentIndex();
    restoreText();
}

void FormatBox::restoreText()
{
    setCurrentIndex(m_chosen);
    setEditText(itemText(m_chosen));
    lineEdit()->setCursorPosition(0);
}

void FormatBox::setSource(const XvFormat *format)
{
    if (!m_withSame)
        return;
    setItemText(0, format ? tr("As source  -  %1").arg(QString::fromStdString(format->id)) : tr("As source"));
    restoreText();
}

const XvFormat *FormatBox::format() const { return reinterpret_cast<const XvFormat *>(itemData(m_chosen).value<quintptr>()); }

void FormatBox::setFormat(const XvFormat *format)
{
    m_fullRange = false;
    for (int i = 0; i < count(); ++i)
        if (reinterpret_cast<const XvFormat *>(itemData(i).value<quintptr>()) == format && (model()->index(i, 0).flags() & Qt::ItemIsEnabled)) {
            m_chosen = i;
            break;
        }
    restoreText();
}
