#include "AutomationEditor.h"
#include "../../Core/Model/Automation.h"
#include "../../Core/Plugins/PluginContracts.h"
#include "../../Core/ProfileManager/ProfileManager.h"
#include "../../Ui/UiWidgets.h"

#include <ElaCalendarPicker.h>
#include <ElaCheckBox.h>
#include <ElaComboBox.h>
#include <ElaFlowLayout.h>
#include <ElaLineEdit.h>
#include <ElaMenu.h>
#include <ElaPlainTextEdit.h>
#include <ElaPushButton.h>
#include <ElaScrollArea.h>
#include <ElaScrollPageArea.h>
#include <ElaSpinBox.h>
#include <ElaText.h>
#include <ElaTheme.h>
#include <ElaToggleSwitch.h>
#include <ElaWidgetToolsDef.h>
#include <QDate>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QJsonDocument>
#include <QMenu>
#include <QPointer>
#include <QRegularExpression>
#include <QScrollArea>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QTimer>
#include <QVBoxLayout>
#include <algorithm>

namespace
{
using namespace AppUi;
using Changed = std::function<void()>;

const QStringList dayNames{QStringLiteral("周一"), QStringLiteral("周二"), QStringLiteral("周三"),
                           QStringLiteral("周四"), QStringLiteral("周五"), QStringLiteral("周六"),
                           QStringLiteral("周日")};
const QStringList operators{QStringLiteral("=="), QStringLiteral("!="), QStringLiteral(">"),
                            QStringLiteral(">="), QStringLiteral("<"), QStringLiteral("<="),
                            QStringLiteral("contains")};

ElaPushButton* compactButton(const QString& title, QWidget* parent, bool accent = false)
{
    auto* result = button(title, parent, accent);
    result->setMinimumWidth(qMax(36, result->fontMetrics().horizontalAdvance(title) + 28));
    result->setFixedHeight(32);
    return result;
}

void setTextWeight(ElaText* label, QFont::Weight weight)
{
    auto font = label->font();
    font.setWeight(weight);
    label->setFont(font);
}

QJsonObject pluginSpec(const QJsonArray& plugins, const QString& role, const QString& plugin, const QString& id)
{
    for (const auto& value : plugins) {
        const auto obj = value.toObject();
        if (obj.value("automation").toString() == role && obj.value("plugin").toString() == plugin &&
            obj.value("id").toString() == id)
            return obj;
    }
    return {};
}

bool schemaObject(const QJsonObject& spec)
{
    return spec.value("inputSchema").toObject().value("type").toString() == "object";
}

QJsonValue parseJsonValue(const QString& raw, bool* ok)
{
    const auto doc = QJsonDocument::fromJson("[" + raw.toUtf8() + "]");
    const auto array = doc.array();
    if (!doc.isArray() || array.size() != 1) {
        if (ok) *ok = false;
        return {};
    }
    if (ok) *ok = true;
    return array.at(0);
}

QString compactJson(const QJsonObject& object)
{
    return QString::fromUtf8(QJsonDocument(object).toJson(QJsonDocument::Compact));
}

QString jsonValueText(const QJsonValue& value)
{
    if (value.isString()) return value.toString();
    if (value.isBool()) return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    if (value.isDouble()) {
        const double number = value.toDouble();
        if (number == static_cast<double>(qint64(number))) return QString::number(qint64(number));
        return QString::number(number, 'g', 15);
    }
    if (value.isObject()) return compactJson(value.toObject());
    if (value.isArray())
        return QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Compact));
    return {};
}

QWidget* fieldBlock(QWidget* parent, const QString& label, QWidget* control, const QString& hint = {})
{
    auto* block = new QWidget(parent);
    auto* layout = new QVBoxLayout(block);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(text(label, block, 12));
    layout->addWidget(control);
    if (!hint.isEmpty())
        layout->addWidget(text(hint, block, 11));
    return block;
}

void addField(QVBoxLayout* layout, QWidget* parent, const QString& label, QWidget* control,
              const QString& hint = {})
{
    layout->addWidget(fieldBlock(parent, label, control, hint));
}

ElaLineEdit* lineEdit(QWidget* parent, const QString& value, const QString& placeholder, const Changed& changed)
{
    auto* edit = new ElaLineEdit(parent);
    edit->setText(value);
    edit->setPlaceholderText(placeholder);
    edit->setClearButtonEnabled(true);
    if (changed)
        QObject::connect(edit, &ElaLineEdit::textEdited, parent, [changed](const QString&) { changed(); });
    return edit;
}

struct PathInput
{
    QWidget* widget = nullptr;
    ElaLineEdit* edit = nullptr;
};

PathInput pathInput(QWidget* parent, const QString& value, const QString& placeholder, bool directory,
                    const QString& filter, const Changed& changed)
{
    auto* host = new QWidget(parent);
    auto* layout = new QHBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(6);
    auto* edit = lineEdit(host, value, placeholder, changed);
    auto* browse = compactButton(QStringLiteral("浏览…"), host);
    browse->setAccessibleName(QStringLiteral("浏览"));
    layout->addWidget(edit, 1);
    layout->addWidget(browse);
    QObject::connect(browse, &ElaPushButton::clicked, host, [host, edit, directory, filter, changed] {
        const QString selected = directory ? QFileDialog::getExistingDirectory(host, QStringLiteral("选择目录"), edit->text())
                                           : QFileDialog::getOpenFileName(host, QStringLiteral("选择文件"), edit->text(), filter);
        if (selected.isEmpty()) return;
        edit->setText(selected);
        if (changed) changed();
    });
    return {host, edit};
}

QString headerRoleName(const QString& role)
{
    if (role == "variable") return QStringLiteral("变量");
    return QStringLiteral("插件");
}

QStringList categoryOrder(bool tests)
{
    if (tests)
        return {QStringLiteral("组合"), QStringLiteral("课程与时间"), QStringLiteral("上一步结果"),
                QStringLiteral("变量"), QStringLiteral("插件条件")};
    return {QStringLiteral("提醒与媒体"), QStringLiteral("程序与文件"), QStringLiteral("窗口与系统"),
            QStringLiteral("课程与档案"), QStringLiteral("网络与数据"), QStringLiteral("流程控制"),
            QStringLiteral("插件与变量")};
}

QString categoryOf(const QString& id, bool tests, bool plugin)
{
    if (plugin) return tests ? QStringLiteral("插件条件") : QStringLiteral("插件与变量");
    if (tests) {
        if (id == "all" || id == "any" || id == "not") return QStringLiteral("组合");
        if (id == "var") return QStringLiteral("变量");
        if (id == "成功" || id == "结果" || id == "code") return QStringLiteral("上一步结果");
        return QStringLiteral("课程与时间");
    }
    if (id == "notify" || id == "beep" || id == "audio" || id == "speech") return QStringLiteral("提醒与媒体");
    if (id == "cmd" || id == "powershell" || id == "launch" || id == "open" || id == "wait")
        return QStringLiteral("程序与文件");
    if (id == "volume" || id == "mute" || id == "unmute" || id == "lock" || id == "shutdown" ||
        id == "restart" || id == "show" || id == "hide" || id == "minimize" || id == "close")
        return QStringLiteral("窗口与系统");
    if (id == "barOn" || id == "barOff" || id == "timerOn" || id == "timerOff" || id == "switch")
        return QStringLiteral("课程与档案");
    if (id == "get" || id == "post" || id == "set") return QStringLiteral("网络与数据");
    return QStringLiteral("流程控制");
}

bool nodeHasData(const QJsonObject& node)
{
    for (const auto& key : {"a", "b", "c", "save"})
        if (!node.value(key).toString().isEmpty()) return true;
    if (!node.value("args").toObject().isEmpty()) return true;
    for (const auto& key : {"tests", "steps", "else"})
        if (!node.value(key).toArray().isEmpty()) return true;
    return false;
}

// Edits a plugin's object-shaped input schema while preserving unknown args.
class ArgsEditor final : public QWidget
{
public:
    ArgsEditor(const QJsonObject& schema, const QJsonObject& initial, Changed changed, QWidget* parent)
        : QWidget(parent), schema_(schema), initial_(initial), changed_(std::move(changed))
    {
        auto* layout = new QVBoxLayout(this);
        layout->setContentsMargins(0, 0, 0, 0);
        layout->setSpacing(10);
        const bool object = schema_.value("type").toString() == "object";
        unsupported_ = !object;
        if (unsupported_) {
            layout->addWidget(text(QStringLiteral("这个插件使用非对象类型的输入参数，当前无法可视化编辑。原有参数会保留，但保存前请检查插件兼容性。"),
                                   this, 12));
            return;
        }
        const auto properties = schema_.value("properties").toObject();
        const auto required = schema_.value("required").toArray();
        for (auto it = properties.begin(); it != properties.end(); ++it)
            buildField(layout, it.key(), it.value().toObject(), required.contains(it.key()));
    }

    bool read(QJsonObject& args, QString& error, QWidget** bad)
    {
        args = initial_;
        if (unsupported_) {
            error = QStringLiteral("插件输入参数不是对象类型，无法保存。");
            if (bad) *bad = this;
            return false;
        }
        for (auto& reader : readers_) {
            if (!reader(args, error, bad)) return false;
        }
        const QString invalid = Plugins::validateJson(args, schema_);
        if (!invalid.isEmpty()) {
            error = QStringLiteral("插件参数无效：%1").arg(invalid);
            if (bad) *bad = this;
            return false;
        }
        return true;
    }

private:
    void markChanged() const
    {
        if (changed_) changed_();
    }

    static QString valueHint(const QJsonObject& prop, const QString& fallback = {})
    {
        const QString description = prop.value("description").toString();
        return description.isEmpty() ? fallback : description;
    }

    void addReader(const QString& key, const QString& type, bool required,
                   std::function<bool(QJsonObject&, QString&, QWidget**)> read)
    {
        readers_.append([key, type, required, read](QJsonObject& args, QString& error, QWidget** bad) {
            Q_UNUSED(type);
            Q_UNUSED(required);
            return read(args, error, bad);
        });
    }

    void buildField(QVBoxLayout* layout, const QString& key, const QJsonObject& prop, bool required)
    {
        const QString type = prop.value("type").toString();
        const QString label = key + (required ? QStringLiteral(" *") : QStringLiteral("（可选）"));
        const QString hint = valueHint(prop);
        if (type == "boolean") {
            auto* combo = new ElaComboBox(this);
            combo->addItem(QStringLiteral("未设置"), -1);
            combo->addItem(QStringLiteral("是"), 1);
            combo->addItem(QStringLiteral("否"), 0);
            int index = 0;
            if (initial_.contains(key) && initial_.value(key).isBool())
                index = initial_.value(key).toBool() ? 1 : 2;
            combo->setCurrentIndex(index);
            connect(combo, &ElaComboBox::currentIndexChanged, this, [this] { markChanged(); });
            addReader(key, type, required,
                      [this, combo, key, required, label](QJsonObject& args, QString& error, QWidget** bad) {
                          const int value = combo->currentData().toInt();
                          if (value < 0) {
                              if (required) {
                                  error = QStringLiteral("请选择“%1”。").arg(label);
                                  if (bad) *bad = this;
                                  return false;
                              }
                              args.remove(key);
                          } else
                              args.insert(key, value == 1);
                          return true;
                      });
            addField(layout, this, label, combo, hint);
            return;
        }
        if (type == "string" && prop.value("enum").isArray()) {
            const auto values = prop.value("enum").toArray();
            bool strings = true;
            for (const auto& value : values) strings &= value.isString();
            if (strings) {
                auto* combo = new ElaComboBox(this);
                if (!required) combo->addItem(QStringLiteral("未设置"), QString());
                for (const auto& value : values) combo->addItem(value.toString(), value.toString());
                const int index = combo->findData(initial_.value(key).toString());
                combo->setCurrentIndex(qMax(0, index));
                connect(combo, &ElaComboBox::currentIndexChanged, this, [this] { markChanged(); });
                addReader(key, type, required,
                          [this, combo, key, required, label](QJsonObject& args, QString& error, QWidget** bad) {
                              const QString value = combo->currentData().toString();
                              if (!required && combo->currentIndex() == 0 && value.isEmpty()) {
                                  args.remove(key);
                                  return true;
                              }
                              if (value.isEmpty() && combo->currentText().isEmpty()) {
                                  error = QStringLiteral("请选择“%1”。").arg(label);
                                  if (bad) *bad = this;
                                  return false;
                              }
                              args.insert(key, value);
                              return true;
                          });
                addField(layout, this, label, combo, hint);
                return;
            }
        }
        if (type == "string") {
            auto* input = lineEdit(this, initial_.value(key).toString(), hint, [this] { markChanged(); });
            addReader(key, type, required,
                      [this, input, key, required, label](QJsonObject& args, QString& error, QWidget** bad) {
                          const QString value = input->text();
                          if (value.isEmpty()) {
                              if (required) {
                                  error = QStringLiteral("请填写“%1”。").arg(label);
                                  if (bad) *bad = this;
                                  return false;
                              }
                              args.remove(key);
                          } else
                              args.insert(key, value);
                          return true;
                      });
            addField(layout, this, label, input, hint);
            return;
        }
        if (type == "integer" || type == "number" || type == "array" || type == "object" || type.isEmpty()) {
            const bool multiline = type == "object" || type == "array";
            QWidget* input = nullptr;
            std::function<QString()> value;
            if (multiline) {
                auto* edit = new ElaPlainTextEdit(this);
                const QJsonValue initial = initial_.value(key);
                if (!initial.isUndefined())
                    edit->setPlainText(jsonValueText(initial));
                edit->setPlaceholderText(type == "array" ? QStringLiteral("[…]") : QStringLiteral("{…}"));
                edit->setMinimumHeight(74);
                connect(edit, &QPlainTextEdit::textChanged, this, [this] { markChanged(); });
                input = edit;
                value = [edit] { return edit->toPlainText(); };
            } else {
                auto* edit = lineEdit(this, jsonValueText(initial_.value(key)),
                                     type == "integer" ? QStringLiteral("整数") : QStringLiteral("数字"),
                                     [this] { markChanged(); });
                input = edit;
                value = [edit] { return edit->text(); };
            }
            addReader(key, type, required,
                      [this, input, value, key, required, label, type](QJsonObject& args, QString& error, QWidget** bad) {
                          const QString raw = value().trimmed();
                          if (raw.isEmpty()) {
                              if (required) {
                                  error = QStringLiteral("请填写“%1”。").arg(label);
                                  if (bad) *bad = input;
                                  return false;
                              }
                              args.remove(key);
                              return true;
                          }
                          if (type == "integer") {
                              static const QRegularExpression integer(QStringLiteral("^-?\\d+$"));
                              if (!integer.match(raw).hasMatch()) {
                                  error = QStringLiteral("“%1”需要填写整数。").arg(label);
                                  if (bad) *bad = input;
                                  return false;
                              }
                              args.insert(key, raw.toLongLong());
                              return true;
                          }
                          bool ok = false;
                          const QJsonValue parsed = parseJsonValue(raw, &ok);
                          const bool matches = ok && (type == "number" ? parsed.isDouble()
                                                         : type == "array" ? parsed.isArray()
                                                         : type == "object" ? parsed.isObject()
                                                                            : true);
                          if (!matches) {
                              error = QStringLiteral("“%1”不是有效的 %2。").arg(label, type);
                              if (bad) *bad = input;
                              return false;
                          }
                          args.insert(key, parsed);
                          return true;
                      });
            addField(layout, this, label, input, hint);
            return;
        }
        // Unknown schema types are kept as JSON text and validated by the plugin schema.
        auto* input = lineEdit(this, initial_.contains(key) ? jsonValueText(initial_.value(key)) : QString(),
                               type, [this] { markChanged(); });
        addReader(key, type, required,
                  [this, input, key, required, label, type](QJsonObject& args, QString& error, QWidget** bad) {
                      const QString raw = input->text().trimmed();
                      if (raw.isEmpty()) {
                          if (required) {
                              error = QStringLiteral("请填写“%1”。").arg(label);
                              if (bad) *bad = this;
                              return false;
                          }
                          args.remove(key);
                          return true;
                      }
                      bool ok = false;
                      const QJsonValue parsed = parseJsonValue(raw, &ok);
                      if (!ok) {
                          error = QStringLiteral("“%1”不是有效的 %2。").arg(label, type);
                          if (bad) *bad = input;
                          return false;
                      }
                      args.insert(key, parsed);
                      return true;
                  });
        addField(layout, this, label, input, hint);
    }

    QJsonObject schema_;
    QJsonObject initial_;
    Changed changed_;
    bool unsupported_ = false;
    QVector<std::function<bool(QJsonObject&, QString&, QWidget**)>> readers_;
};

// Key/value header editor; stored as a compact JSON object string in node.b.
class HeadersEditor final : public QWidget
{
public:
    HeadersEditor(const QString& raw, Changed changed, QWidget* parent)
        : QWidget(parent), changed_(std::move(changed))
    {
        layout_ = new QVBoxLayout(this);
        layout_->setContentsMargins(0, 0, 0, 0);
        layout_->setSpacing(6);
        QJsonObject object;
        if (!raw.trimmed().isEmpty()) {
            const auto doc = QJsonDocument::fromJson(raw.toUtf8());
            if (doc.isObject())
                object = doc.object();
            else {
                auto* edit = new ElaPlainTextEdit(this);
                edit->setPlainText(raw);
                edit->setMinimumHeight(74);
                raw_ = edit;
                layout_->addWidget(edit);
                connect(edit, &QPlainTextEdit::textChanged, this, [this] { if (changed_) changed_(); });
                return;
            }
        }
        for (auto it = object.begin(); it != object.end(); ++it) {
            const QString key = it.key();
            addRow(key, jsonValueText(it.value()), true);
        }
        add_ = compactButton(QStringLiteral("＋ 添加请求头"), this);
        layout_->addWidget(add_, 0, Qt::AlignLeft);
        connect(add_, &ElaPushButton::clicked, this, [this] { addRow({}, {}, true); });
    }

    bool read(QString& output, QString& error, QWidget** bad)
    {
        if (raw_) {
            const QString raw = raw_->toPlainText();
            if (raw.trimmed().isEmpty()) {
                output.clear();
                return true;
            }
            const auto doc = QJsonDocument::fromJson(raw.toUtf8());
            if (!doc.isObject()) {
                error = QStringLiteral("请求头必须是 JSON 对象，例如 {\"Authorization\":\"Bearer …\"}。");
                if (bad) *bad = raw_;
                return false;
            }
            output = compactJson(doc.object());
            return true;
        }
        QJsonObject object;
        for (const auto& row : rows_) {
            const QString key = row.key->text().trimmed();
            const QString value = row.value->text();
            if (key.isEmpty() && value.isEmpty()) continue;
            if (key.isEmpty()) {
                error = QStringLiteral("请求头名称不能为空。");
                if (bad) *bad = row.key;
                return false;
            }
            if (object.contains(key)) {
                error = QStringLiteral("请求头“%1”重复。").arg(key);
                if (bad) *bad = row.key;
                return false;
            }
            object.insert(key, value);
        }
        output = object.isEmpty() ? QString() : compactJson(object);
        return true;
    }

    QWidget* firstRow()
    {
        return rows_.isEmpty() ? this : rows_.first().host;
    }

private:
    struct Row
    {
        QWidget* host = nullptr;
        ElaLineEdit* key = nullptr;
        ElaLineEdit* value = nullptr;
    };

    void addRow(const QString& key, const QString& value, bool)
    {
        auto* host = new QWidget(this);
        auto* row = new QHBoxLayout(host);
        row->setContentsMargins(0, 0, 0, 0);
        row->setSpacing(6);
        auto* keyEdit = lineEdit(host, key, QStringLiteral("名称"), [this] { if (changed_) changed_(); });
        auto* valueEdit = lineEdit(host, value, QStringLiteral("值"), [this] { if (changed_) changed_(); });
        auto* remove = compactButton(QStringLiteral("删除"), host);
        row->addWidget(keyEdit, 2);
        row->addWidget(valueEdit, 3);
        row->addWidget(remove);
        if (add_)
            layout_->insertWidget(layout_->indexOf(add_), host);
        else
            layout_->addWidget(host);
        rows_.append({host, keyEdit, valueEdit});
        connect(remove, &ElaPushButton::clicked, this, [this, host] {
            for (int i = rows_.size() - 1; i >= 0; --i) {
                if (rows_[i].host != host) continue;
                rows_.removeAt(i);
                layout_->removeWidget(host);
                host->hide();
                host->deleteLater();
                if (changed_) changed_();
                break;
            }
        });
        if (changed_) changed_();
    }

    QVBoxLayout* layout_ = nullptr;
    ElaPushButton* add_ = nullptr;
    ElaPlainTextEdit* raw_ = nullptr;
    Changed changed_;
    QVector<Row> rows_;
};

struct Choice
{
    QString id;
    QString label;
    QJsonObject spec;
    QString plugin;
    QString pluginId;
    bool pluginChoice = false;
};

struct Reader
{
    QString key;
    std::function<QString(QString&)> read;
};

class FlowEditor;
class NodeEditor;

class FlowEditor final : public QWidget
{
public:
    FlowEditor(bool tests, const QJsonArray& nodes, const QJsonArray& plugins, int depth, QWidget* parent);
    QJsonArray read(QString& error, QWidget** bad);
    void clearErrors();
    void notifyChanged();
    void addNode(const QJsonObject& node = {});
    void removeNode(NodeEditor* node);
    void moveNode(NodeEditor* node, int delta);
    void refreshNodes();
    std::function<void()> onChanged;
    bool tests() const { return tests_; }
    int depth() const { return depth_; }

private:
    bool tests_;
    QJsonArray plugins_;
    int depth_;
    QWidget* nodesHost_ = nullptr;
    QVBoxLayout* nodesLayout_ = nullptr;
    ElaText* empty_ = nullptr;
    ElaPushButton* add_ = nullptr;
    QVector<NodeEditor*> nodes_;
};

class NodeEditor final : public ElaScrollPageArea
{
public:
    NodeEditor(FlowEditor* owner, bool tests, const QJsonObject& node, const QJsonArray& plugins, QWidget* parent);

    QJsonObject read(QString& error, QWidget** bad);
    void clearError();
    QWidget* invalidWidget() const { return invalid_ ? invalid_ : const_cast<NodeEditor*>(this); }
    void setMoveState(bool canUp, bool canDown);
    void focusFirstField();
    Changed onChanged;

private:
    void buildChoices();
    void buildMenu();
    void chooseChoice(int index);
    void rebuildBody();
    void buildStepBody();
    void buildTestBody();
    void addLineField(const QString& key, const QString& label, const QString& value, const QString& placeholder,
                      bool required = false, bool multiline = false, bool trim = false, const QString& hint = {});
    void addSpinField(const QString& key, const QString& label, int value, int minimum, int maximum,
                      const QString& suffix, const QString& emptyText = {}, const QString& hint = {});
    void addSaveField(bool required);
    FlowEditor* addChildFlow(QVBoxLayout* layout, const QString& title, bool tests, const QJsonArray& nodes,
                             FlowEditor** slot);
    void setOwnError(const QString& message, QWidget* field);
    void touch();

    FlowEditor* owner_;
    bool tests_;
    QJsonArray plugins_;
    QJsonObject original_;
    QString originalType_;
    QString originalPlugin_;
    QString originalId_;
    QList<Choice> choices_;
    Choice current_;
    bool missing_ = false;
    bool unknown_ = false;
    bool touched_ = false;
    bool ownInvalid_ = false;
    QWidget* invalid_ = nullptr;
    QVBoxLayout* layout_ = nullptr;
    ElaPushButton* typeButton_ = nullptr;
    ElaPushButton* upButton_ = nullptr;
    ElaPushButton* downButton_ = nullptr;
    ElaPushButton* removeButton_ = nullptr;
    ElaMenu* menu_ = nullptr;
    ElaText* errorLabel_ = nullptr;
    QWidget* bodyHost_ = nullptr;
    QVBoxLayout* bodyLayout_ = nullptr;
    QVector<Reader> readers_;
    std::function<bool(QJsonObject&, QString&, QWidget**)> pluginReader_;
    HeadersEditor* headers_ = nullptr;
    FlowEditor* testsFlow_ = nullptr;
    FlowEditor* stepsFlow_ = nullptr;
    FlowEditor* elseFlow_ = nullptr;
};

FlowEditor::FlowEditor(bool tests, const QJsonArray& nodes, const QJsonArray& plugins, int depth, QWidget* parent)
    : QWidget(parent), tests_(tests), plugins_(plugins), depth_(depth)
{
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(8);
    empty_ = text(tests ? QStringLiteral("还没有条件，点击下方按钮添加。")
                        : QStringLiteral("还没有动作，点击下方按钮添加。"),
                  this, 12);
    outer->addWidget(empty_);
    nodesHost_ = new QWidget(this);
    nodesLayout_ = new QVBoxLayout(nodesHost_);
    nodesLayout_->setContentsMargins(0, 0, 0, 0);
    nodesLayout_->setSpacing(8);
    outer->addWidget(nodesHost_);
    add_ = compactButton(tests ? QStringLiteral("＋ 添加条件或分组") : QStringLiteral("＋ 添加动作"), this);
    add_->setObjectName(tests ? QStringLiteral("addAutomationCondition") : QStringLiteral("addAutomationAction"));
    add_->setEnabled(depth_ <= 12);
    outer->addWidget(add_, 0, Qt::AlignLeft);
    outer->addStretch(1);
    connect(add_, &ElaPushButton::clicked, this, [this] { addNode(); });
    for (const auto& value : nodes) addNode(value.toObject());
}

void FlowEditor::addNode(const QJsonObject& node)
{
    auto object = node;
    if (!object.contains("type"))
        object.insert("type", tests_ ? QStringLiteral("科目") : QStringLiteral("notify"));
    auto* editor = new NodeEditor(this, tests_, object, plugins_, nodesHost_);
    editor->onChanged = [this] { notifyChanged(); };
    nodesLayout_->addWidget(editor);
    nodes_.append(editor);
    refreshNodes();
}

void FlowEditor::removeNode(NodeEditor* node)
{
    const int index = nodes_.indexOf(node);
    if (index < 0) return;
    nodes_.removeAt(index);
    nodesLayout_->removeWidget(node);
    node->hide();
    node->deleteLater();
    refreshNodes();
    notifyChanged();
}

void FlowEditor::moveNode(NodeEditor* node, int delta)
{
    const int index = nodes_.indexOf(node);
    const int target = index + delta;
    if (index < 0 || target < 0 || target >= nodes_.size()) return;
    nodes_.move(index, target);
    nodesLayout_->removeWidget(node);
    nodesLayout_->insertWidget(target, node);
    refreshNodes();
    notifyChanged();
}

void FlowEditor::refreshNodes()
{
    for (int i = 0; i < nodes_.size(); ++i)
        nodes_[i]->setMoveState(i > 0, i + 1 < nodes_.size());
    empty_->setVisible(nodes_.isEmpty());
}

void FlowEditor::notifyChanged()
{
    if (onChanged) onChanged();
}

void FlowEditor::clearErrors()
{
    for (auto* node : nodes_) node->clearError();
}

QJsonArray FlowEditor::read(QString& error, QWidget** bad)
{
    QJsonArray result;
    clearErrors();
    for (auto* node : nodes_) {
        QString nodeError;
        QWidget* nodeBad = nullptr;
        const QJsonObject value = node->read(nodeError, &nodeBad);
        if (!nodeError.isEmpty()) {
            error = nodeError;
            if (bad) *bad = nodeBad ? nodeBad : node->invalidWidget();
            return {};
        }
        result.append(value);
    }
    if (tests_ && result.isEmpty()) {
        error = QStringLiteral("请至少添加一个条件或分组。");
        if (bad) *bad = this;
        return {};
    }
    return result;
}

NodeEditor::NodeEditor(FlowEditor* owner, bool tests, const QJsonObject& node, const QJsonArray& plugins, QWidget* parent)
    : ElaScrollPageArea(parent), owner_(owner), tests_(tests), plugins_(plugins), original_(node),
      originalType_(node.value("type").toString()), originalPlugin_(node.value("plugin").toString()),
      originalId_(node.value("id").toString())
{
    configureCard(this);
    setObjectName(QStringLiteral("automationNodeCard"));
    layout_ = new QVBoxLayout(this);
    configureCardLayout(layout_);
    layout_->setContentsMargins(12, 10, 12, 10);
    layout_->setSpacing(8);

    auto* header = new QHBoxLayout;
    header->setSpacing(4);
    typeButton_ = compactButton({}, this);
    typeButton_->setObjectName(QStringLiteral("automationNodeType"));
    typeButton_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    upButton_ = compactButton(QStringLiteral("上移"), this);
    downButton_ = compactButton(QStringLiteral("下移"), this);
    removeButton_ = compactButton(QStringLiteral("删除"), this);
    upButton_->setToolTip(QStringLiteral("上移"));
    downButton_->setToolTip(QStringLiteral("下移"));
    removeButton_->setToolTip(QStringLiteral("删除"));
    header->addWidget(typeButton_);
    header->addStretch(1);
    header->addWidget(upButton_);
    header->addWidget(downButton_);
    header->addWidget(removeButton_);
    layout_->addLayout(header);

    errorLabel_ = text({}, this, 12);
    errorLabel_->setWordWrap(true);
    errorLabel_->hide();
    layout_->addWidget(errorLabel_);

    bodyHost_ = new QWidget(this);
    bodyHost_->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);
    bodyLayout_ = new QVBoxLayout(bodyHost_);
    bodyLayout_->setContentsMargins(0, 0, 0, 0);
    bodyLayout_->setSpacing(10);
    layout_->addWidget(bodyHost_);
    layout_->addStretch(1);

    buildChoices();
    buildMenu();
    typeButton_->setText(current_.label + QStringLiteral(" ▾"));
    touched_ = nodeHasData(original_);

    connect(upButton_, &ElaPushButton::clicked, this, [this] { owner_->moveNode(this, -1); });
    connect(downButton_, &ElaPushButton::clicked, this, [this] { owner_->moveNode(this, 1); });
    connect(removeButton_, &ElaPushButton::clicked, this, [this] { owner_->removeNode(this); });
    rebuildBody();
}

void NodeEditor::buildChoices()
{
    choices_.clear();
    const auto& options = tests_ ? Automation::conditions() : Automation::actions();
    for (const auto& option : options) {
        Choice choice;
        choice.id = option.id;
        choice.label = option.label;
        choices_.append(choice);
    }
    for (const auto& value : plugins_) {
        const auto obj = value.toObject();
        const QString role = obj.value("automation").toString();
        if (tests_ ? role != "condition" : (role != "action" && role != "variable")) continue;
        Choice choice;
        choice.id = QStringLiteral("plugin");
        choice.pluginChoice = true;
        choice.plugin = obj.value("plugin").toString();
        choice.pluginId = obj.value("id").toString();
        choice.spec = obj;
        choice.label = headerRoleName(role) + QStringLiteral(" · ") + obj.value("name").toString() +
                       QStringLiteral(" · ") + choice.plugin;
        choices_.append(choice);
    }
    current_ = {};
    for (const auto& choice : choices_) {
        if (originalType_ == QStringLiteral("plugin")) {
            if (choice.pluginChoice && choice.plugin == originalPlugin_ && choice.pluginId == originalId_) {
                current_ = choice;
                break;
            }
        } else if (!choice.pluginChoice && choice.id == originalType_) {
            current_ = choice;
            break;
        }
    }
    if (current_.id.isEmpty()) {
        if (originalType_ == QStringLiteral("plugin")) {
            missing_ = true;
            current_.id = QStringLiteral("plugin");
            current_.label = QStringLiteral("插件不可用 · %1/%2").arg(originalPlugin_, originalId_);
            current_.plugin = originalPlugin_;
            current_.pluginId = originalId_;
            current_.pluginChoice = true;
        } else {
            unknown_ = true;
            current_.id = originalType_;
            current_.label = originalType_.isEmpty() ? QStringLiteral("请选择类型") : originalType_;
        }
    }
}

void NodeEditor::buildMenu()
{
    menu_ = new ElaMenu(this);
    const auto categories = categoryOrder(tests_);
    for (const auto& category : categories) {
        QMenu* submenu = nullptr;
        for (int i = 0; i < choices_.size(); ++i) {
            const auto& choice = choices_[i];
            if (categoryOf(choice.id, tests_, choice.pluginChoice) != category) continue;
            if (!submenu) submenu = menu_->addMenu(category);
            QAction* action = submenu->addAction(choice.label);
            action->setData(i);
        }
    }
    connect(menu_, &QMenu::triggered, this, [this](QAction* action) {
        if (!action) return;
        bool ok = false;
        const int index = action->data().toInt(&ok);
        if (ok) chooseChoice(index);
    });
    typeButton_->setMenu(menu_);
}

void NodeEditor::chooseChoice(int index)
{
    if (index < 0 || index >= choices_.size()) return;
    const auto& next = choices_[index];
    const bool same = next.id == current_.id && next.plugin == current_.plugin && next.pluginId == current_.pluginId;
    if (same) return;
    if (touched_ && !confirm(this, tests_ ? QStringLiteral("更换条件类型") : QStringLiteral("更换动作类型"),
                             QStringLiteral("更换类型会清空这个节点当前已填写的内容，是否继续？")))
        return;
    current_ = next;
    missing_ = false;
    unknown_ = false;
    touched_ = true;
    typeButton_->setText(current_.label + QStringLiteral(" ▾"));
    rebuildBody();
    touch();
}

void NodeEditor::setMoveState(bool canUp, bool canDown)
{
    upButton_->setEnabled(canUp);
    downButton_->setEnabled(canDown);
}

void NodeEditor::focusFirstField()
{
    if (auto* edit = bodyHost_->findChild<ElaLineEdit*>()) {
        edit->setFocus();
        return;
    }
    if (auto* edit = bodyHost_->findChild<QPlainTextEdit*>()) {
        edit->setFocus();
        return;
    }
    if (auto* combo = bodyHost_->findChild<ElaComboBox*>()) {
        combo->setFocus();
        return;
    }
    typeButton_->setFocus();
}

void NodeEditor::touch()
{
    ownInvalid_ = false;
    invalid_ = nullptr;
    errorLabel_->hide();
    if (onChanged) onChanged();
}

void NodeEditor::setOwnError(const QString& message, QWidget* field)
{
    errorLabel_->setText(message);
    errorLabel_->show();
    invalid_ = field ? field : this;
    ownInvalid_ = true;
}

void NodeEditor::clearError()
{
    errorLabel_->hide();
    errorLabel_->clear();
    invalid_ = nullptr;
    ownInvalid_ = false;
    if (testsFlow_) testsFlow_->clearErrors();
    if (stepsFlow_) stepsFlow_->clearErrors();
    if (elseFlow_) elseFlow_->clearErrors();
}

void NodeEditor::addLineField(const QString& key, const QString& label, const QString& value,
                              const QString& placeholder, bool required, bool multiline, bool trim,
                              const QString& hint)
{
    QWidget* input = nullptr;
    std::function<QString()> getter;
    Changed edited = [this] { touch(); };
    if (multiline) {
        auto* edit = new ElaPlainTextEdit(bodyHost_);
        edit->setPlainText(value);
        edit->setPlaceholderText(placeholder);
        edit->setMinimumHeight(82);
        edit->setMaximumHeight(160);
        QObject::connect(edit, &QPlainTextEdit::textChanged, this, [edited] { edited(); });
        input = edit;
        getter = [edit] { return edit->toPlainText(); };
    } else {
        auto* edit = lineEdit(bodyHost_, value, placeholder, edited);
        input = edit;
        getter = [edit] { return edit->text(); };
    }
    addField(bodyLayout_, bodyHost_, label, input, hint);
    readers_.append({key, [this, getter, input, label, required, trim](QString& error) {
        QString result = getter();
        if (trim) result = result.trimmed();
        if (required && result.trimmed().isEmpty()) {
            error = QStringLiteral("请填写“%1”。").arg(label);
            invalid_ = input;
            ownInvalid_ = true;
            return QString();
        }
        return result;
    }});
}

void NodeEditor::addSpinField(const QString& key, const QString& label, int value, int minimum, int maximum,
                              const QString& suffix, const QString& emptyText, const QString& hint)
{
    auto* spin = new ElaSpinBox(bodyHost_);
    spin->setRange(minimum, maximum);
    spin->setSuffix(suffix);
    spin->setKeyboardTracking(false);
    if (!emptyText.isEmpty()) spin->setSpecialValueText(emptyText);
    spin->setValue(qBound(minimum, value, maximum));
    connect(spin, &ElaSpinBox::valueChanged, this, [this] { touch(); });
    addField(bodyLayout_, bodyHost_, label, spin, hint);
    readers_.append({key, [spin, emptyText](QString&) {
        if (!emptyText.isEmpty() && spin->value() == 0) return QString();
        return QString::number(spin->value());
    }});
}

void NodeEditor::addSaveField(bool required)
{
    auto* host = new QWidget(bodyHost_);
    auto* layout = new QVBoxLayout(host);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(4);
    layout->addWidget(text(required ? QStringLiteral("结果存入变量 *") : QStringLiteral("结果存入变量（可选）"), host, 12));
    auto* edit = lineEdit(host, original_.value("save").toString(), QStringLiteral("例如 输出"), [this] { touch(); });
    layout->addWidget(edit);
    layout->addWidget(text(required ? QStringLiteral("插件变量必须填写变量名，后续可用 {变量名} 引用。")
                                    : QStringLiteral("填写后可在后续动作或条件中用 {变量名} 引用。"), host, 11));
    bodyLayout_->addWidget(host);
    readers_.append({"save", [this, edit, required](QString& error) {
        const QString value = edit->text().trimmed();
        if (required && value.isEmpty()) {
            error = QStringLiteral("请填写插件变量名称。");
            invalid_ = edit;
            ownInvalid_ = true;
            return QString();
        }
        return value;
    }});
}

FlowEditor* NodeEditor::addChildFlow(QVBoxLayout* layout, const QString& title, bool tests, const QJsonArray& nodes,
                                     FlowEditor** slot)
{
    auto* label = text(title, bodyHost_, 13);
    setTextWeight(label, QFont::Medium);
    layout->addWidget(label);
    auto* flow = new FlowEditor(tests, nodes, plugins_, owner_->depth() + 1, bodyHost_);
    flow->onChanged = [this] { touch(); };
    layout->addWidget(flow);
    *slot = flow;
    return flow;
}

void NodeEditor::rebuildBody()
{
    readers_.clear();
    pluginReader_ = nullptr;
    headers_ = nullptr;
    testsFlow_ = nullptr;
    stepsFlow_ = nullptr;
    elseFlow_ = nullptr;
    invalid_ = nullptr;
    ownInvalid_ = false;
    errorLabel_->hide();
    while (QLayoutItem* item = bodyLayout_->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    if (missing_) {
        bodyLayout_->addWidget(text(QStringLiteral("这个插件当前不可用，原有配置已完整保留。重新安装或启用插件后即可继续编辑；也可以更换类型。"),
                                    bodyHost_, 12));
        return;
    }
    if (unknown_) {
        bodyLayout_->addWidget(text(QStringLiteral("无法识别这个节点类型，原有配置已保留。可以更换为其他类型。"), bodyHost_, 12));
        return;
    }
    if (current_.pluginChoice) {
        const auto schema = current_.spec.value("inputSchema").toObject();
        const QString description = current_.spec.value("description").toString();
        if (!description.isEmpty())
            bodyLayout_->addWidget(text(description, bodyHost_, 12));
        const QJsonObject source = originalType_ == QStringLiteral("plugin") && originalPlugin_ == current_.plugin &&
                                           originalId_ == current_.pluginId
                                       ? original_.value("args").toObject()
                                       : QJsonObject{};
        auto* args = new ArgsEditor(schema, source, [this] { touch(); }, bodyHost_);
        bodyLayout_->addWidget(args);
        pluginReader_ = [this, args, schema](QJsonObject& result, QString& error, QWidget** bad) {
            QJsonObject values;
            QWidget* localBad = nullptr;
            if (!args->read(values, error, &localBad)) {
                invalid_ = localBad ? localBad : args;
                ownInvalid_ = true;
                if (bad) *bad = invalid_;
                return false;
            }
            Q_UNUSED(schema);
            result.insert("args", values);
            result.insert("plugin", current_.plugin);
            result.insert("id", current_.pluginId);
            return true;
        };
        if (!tests_) {
            const bool required = current_.spec.value("automation").toString() == QStringLiteral("variable");
            addSaveField(required);
        }
        return;
    }
    if (tests_)
        buildTestBody();
    else
        buildStepBody();
}

void NodeEditor::buildStepBody()
{
    const QString t = current_.id;
    const bool same = originalType_ == t;
    auto source = [&](const QString& key) { return same ? original_.value(key).toString() : QString(); };
    const QJsonArray sourceSteps = same ? original_.value("steps").toArray() : QJsonArray{};
    const QJsonArray sourceElse = same ? original_.value("else").toArray() : QJsonArray{};
    const QJsonArray sourceTests = same ? original_.value("tests").toArray() : QJsonArray{};

    if (t == "notify") {
        addLineField("a", QStringLiteral("提醒正文 *"), source("a"), QStringLiteral("例如 第{节次}节是{科目}，请带好水"),
                     true, true, false, QStringLiteral("可用 {科目}、{节次}、{日期}、{时间}、{结果} 或 {变量名}。"));
        addLineField("b", QStringLiteral("标题（可选）"), source("b"), QStringLiteral("留空则使用默认标题"));
        addSpinField("c", QStringLiteral("显示秒数"), source("c").toInt(), 0, 3600, QStringLiteral(" 秒"),
                     QStringLiteral("默认（5 秒）"));
        return;
    }
    if (t == "cmd" || t == "powershell") {
        addLineField("a", t == "cmd" ? QStringLiteral("命令 *") : QStringLiteral("PowerShell 命令 *"), source("a"),
                     QStringLiteral("每行一条命令"), true, true, false);
        addLineField("save", QStringLiteral("结果存入变量（可选）"), source("save"), QStringLiteral("例如 输出"));
        return;
    }
    if (t == "launch") {
        auto program = pathInput(bodyHost_, source("a"), QStringLiteral("程序路径"), false,
                                 QStringLiteral("程序 (*.exe);;所有文件 (*)"), [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("程序路径 *"), program.widget);
        readers_.append({"a", [this, edit = program.edit](QString& error) {
            const QString value = edit->text().trimmed();
            if (value.isEmpty()) {
                error = QStringLiteral("请填写程序路径。");
                invalid_ = edit;
                ownInvalid_ = true;
            }
            return value;
        }});
        addLineField("b", QStringLiteral("参数（可选）"), source("b"), QStringLiteral("例如 --minimized"));
        auto folder = pathInput(bodyHost_, source("c"), QStringLiteral("工作目录"), true, {}, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("工作目录（可选）"), folder.widget);
        readers_.append({"c", [folder](QString&) { return folder.edit->text().trimmed(); }});
        return;
    }
    if (t == "open" || t == "audio") {
        const bool audio = t == "audio";
        auto file = pathInput(bodyHost_, source("a"), audio ? QStringLiteral("音频文件") : QStringLiteral("路径或网址"),
                              false, audio ? QStringLiteral("音频 (*.wav *.mp3 *.wma *.m4a);;所有文件 (*)") : QString(),
                              [this] { touch(); });
        addField(bodyLayout_, bodyHost_, audio ? QStringLiteral("音频文件 *") : QStringLiteral("路径或网址 *"), file.widget);
        readers_.append({"a", [this, edit = file.edit, audio](QString& error) {
            const QString value = edit->text().trimmed();
            if (value.isEmpty()) {
                error = audio ? QStringLiteral("请选择音频文件。") : QStringLiteral("请填写要打开的路径或网址。");
                invalid_ = edit;
                ownInvalid_ = true;
            }
            return value;
        }});
        return;
    }
    if (t == "speech") {
        addLineField("a", QStringLiteral("播报文本 *"), source("a"), QStringLiteral("可以包含 {变量名}"), true, true);
        return;
    }
    if (t == "volume") {
        addSpinField("a", QStringLiteral("音量"), source("a").toInt(), 0, 100, QStringLiteral(" %"));
        return;
    }
    if (t == "wait") {
        addSpinField("a", QStringLiteral("等待时间"), qMax(1, source("a").toInt()), 1, 86400, QStringLiteral(" 秒"));
        return;
    }
    if (t == "get" || t == "post") {
        addLineField("a", QStringLiteral("网址 *"), source("a"), QStringLiteral("https://example.com/api"), true, false, true);
        auto* headers = new HeadersEditor(source("b"), [this] { touch(); }, bodyHost_);
        headers_ = headers;
        addField(bodyLayout_, bodyHost_, QStringLiteral("请求头（可选）"), headers,
                 QStringLiteral("按名称和值填写，例如 Authorization 与 Bearer …。"));
        readers_.append({"b", [this, headers](QString& error) {
            QString value;
            QWidget* bad = nullptr;
            if (!headers->read(value, error, &bad)) {
                invalid_ = bad ? bad : headers;
                ownInvalid_ = true;
                return QString();
            }
            return value;
        }});
        if (t == "post")
            addLineField("c", QStringLiteral("请求体（可选）"), source("c"), QStringLiteral("POST 文本内容"), false, true);
        addLineField("save", QStringLiteral("结果存入变量（可选）"), source("save"), QStringLiteral("例如 响应"));
        return;
    }
    if (t == "set") {
        addLineField("a", QStringLiteral("变量名 *"), source("a"), QStringLiteral("例如 结果文本"), true, false, true);
        addLineField("b", QStringLiteral("变量值"), source("b"), QStringLiteral("可以引用 {结果} 或其他变量"));
        return;
    }
    if (t == "show" || t == "hide" || t == "minimize" || t == "close") {
        addLineField("a", QStringLiteral("程序名 *"), source("a"), QStringLiteral("notepad.exe"), true, false, true);
        return;
    }
    if (t == "switch") {
        addLineField("a", QStringLiteral("目标档案 ID *"), source("a"), QStringLiteral("档案文件名去掉 .json"),
                     true, false, true);
        return;
    }
    if (t == "loop") {
        addSpinField("a", QStringLiteral("重复次数"), qBound(1, source("a").toInt(), 100), 1, 100, QStringLiteral(" 次"));
        addChildFlow(bodyLayout_, QStringLiteral("循环内容"), false, sourceSteps, &stepsFlow_);
        return;
    }
    if (t == "if") {
        auto* conditionLabel = text(QStringLiteral("如果满足以下条件"), bodyHost_, 13);
        setTextWeight(conditionLabel, QFont::Medium);
        bodyLayout_->addWidget(conditionLabel);
        auto* conditions = new FlowEditor(true, sourceTests, plugins_, owner_->depth() + 1, bodyHost_);
        conditions->onChanged = [this] { touch(); };
        bodyLayout_->addWidget(conditions);
        testsFlow_ = conditions;
        addChildFlow(bodyLayout_, QStringLiteral("那么"), false, sourceSteps, &stepsFlow_);
        addChildFlow(bodyLayout_, QStringLiteral("否则"), false, sourceElse, &elseFlow_);
        return;
    }
    // Generic fallback for future built-in actions.
    for (const auto& option : Automation::actions()) {
        if (option.id != t) continue;
        for (int i = 0; i < option.fields.size(); ++i) {
            const QString key(QChar('a' + i));
            addLineField(key, option.fields[i] + (i == 0 ? QStringLiteral(" *") : QString()), source(key), {}, i == 0,
                         false, true);
        }
        return;
    }
}

void NodeEditor::buildTestBody()
{
    const QString t = current_.id;
    const bool same = originalType_ == t;
    auto source = [&](const QString& key) { return same ? original_.value(key).toString() : QString(); };
    if (t == "all" || t == "any" || t == "not") {
        const QString title = t == "any" ? QStringLiteral("满足以下任意一项")
                              : t == "not" ? QStringLiteral("以下条件全部满足时结果为假")
                                           : QStringLiteral("同时满足以下全部条件");
        addChildFlow(bodyLayout_, title, true, same ? original_.value("tests").toArray() : QJsonArray{}, &testsFlow_);
        return;
    }
    auto* op = new ElaComboBox(bodyHost_);
    for (const auto& value : operators) {
        static const QHash<QString, QString> names{{"==", QStringLiteral("等于")},
                                                   {"!=", QStringLiteral("不等于")},
                                                   {">", QStringLiteral("大于")},
                                                   {">=", QStringLiteral("大于等于")},
                                                   {"<", QStringLiteral("小于")},
                                                   {"<=", QStringLiteral("小于等于")},
                                                   {"contains", QStringLiteral("包含")}};
        op->addItem(names.value(value), value);
    }
    op->setCurrentIndex(qMax(0, op->findData(same ? original_.value("op").toString() : QStringLiteral("=="))));
    connect(op, &ElaComboBox::currentIndexChanged, this, [this] { touch(); });
    addField(bodyLayout_, bodyHost_, QStringLiteral("比较方式"), op);
    readers_.append({"op", [op](QString&) { return op->currentData().toString(); }});

    const QString value = source("a");
    if (t == QStringLiteral("科目")) {
        auto* combo = new ElaComboBox(bodyHost_);
        combo->addItem(QStringLiteral("请选择科目"), QString());
        bool found = false;
        for (const auto& subject : ProfileManager::instance().profile().subjects) {
            combo->addItem(subject.name, subject.name);
            if (subject.name == value) found = true;
        }
        if (!value.isEmpty() && !found)
            combo->addItem(value + QStringLiteral("（科目不存在）"), value);
        combo->setCurrentIndex(qMax(0, combo->findData(value)));
        connect(combo, &ElaComboBox::currentIndexChanged, this, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("科目"), combo);
        readers_.append({"a", [this, combo](QString& error) {
            const QString result = combo->currentData().toString();
            if (result.isEmpty()) {
                error = QStringLiteral("请选择要比较的科目。");
                invalid_ = combo;
                ownInvalid_ = true;
            }
            return result;
        }});
        return;
    }
    if (t == QStringLiteral("节次")) {
        auto* spin = new ElaSpinBox(bodyHost_);
        spin->setRange(1, 999);
        spin->setSuffix(QStringLiteral(" 节"));
        spin->setValue(qBound(1, value.toInt(), 999));
        connect(spin, &ElaSpinBox::valueChanged, this, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("节次（比较值）"), spin);
        readers_.append({"a", [spin](QString&) { return QString::number(spin->value()); }});
        return;
    }
    if (t == QStringLiteral("星期")) {
        auto* combo = new ElaComboBox(bodyHost_);
        for (int i = 0; i < 7; ++i) combo->addItem(dayNames[i], QString::number(i + 1));
        combo->setCurrentIndex(qMax(0, combo->findData(value.isEmpty() ? QStringLiteral("1") : value)));
        connect(combo, &ElaComboBox::currentIndexChanged, this, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("来源星期（比较值）"), combo);
        readers_.append({"a", [combo](QString&) { return combo->currentData().toString(); }});
        return;
    }
    if (t == QStringLiteral("成功")) {
        auto* combo = new ElaComboBox(bodyHost_);
        combo->addItem(QStringLiteral("成功（1）"), QStringLiteral("1"));
        combo->addItem(QStringLiteral("失败（0）"), QStringLiteral("0"));
        combo->setCurrentIndex(qMax(0, combo->findData(value.isEmpty() ? QStringLiteral("1") : value)));
        connect(combo, &ElaComboBox::currentIndexChanged, this, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("上一步成功（比较值）"), combo);
        readers_.append({"a", [combo](QString&) { return combo->currentData().toString(); }});
        return;
    }
    if (t == QStringLiteral("日期")) {
        auto* picker = new ElaCalendarPicker(bodyHost_);
        QDate date = QDate::fromString(value, Qt::ISODate);
        if (!date.isValid()) date = QDate::currentDate();
        picker->setSelectedDate(date);
        connect(picker, &ElaCalendarPicker::selectedDateChanged, this, [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("日期（比较值）"), picker);
        readers_.append({"a", [picker](QString&) { return picker->getSelectedDate().toString(Qt::ISODate); }});
        return;
    }
    if (t == QStringLiteral("时间")) {
        auto* edit = lineEdit(bodyHost_, value.isEmpty() ? QStringLiteral("08:00:00") : value,
                              QStringLiteral("HH:mm:ss"), [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("时间（比较值）"), edit,
                 QStringLiteral("使用 24 小时制，例如 08:00:00。"));
        readers_.append({"a", [this, edit](QString& error) {
            const QString raw = edit->text().trimmed();
            QTime time = QTime::fromString(raw, QStringLiteral("HH:mm:ss"));
            if (!time.isValid()) time = QTime::fromString(raw, QStringLiteral("H:mm:ss"));
            if (!time.isValid()) time = QTime::fromString(raw, QStringLiteral("H:mm"));
            if (!time.isValid()) {
                error = QStringLiteral("时间格式应为 HH:mm:ss，例如 08:00:00。");
                invalid_ = edit;
                ownInvalid_ = true;
                return QString();
            }
            return time.toString(QStringLiteral("HH:mm:ss"));
        }});
        return;
    }
    if (t == QStringLiteral("code")) {
        auto* edit = lineEdit(bodyHost_, value.isEmpty() ? QStringLiteral("0") : value, QStringLiteral("例如 200"),
                              [this] { touch(); });
        addField(bodyLayout_, bodyHost_, QStringLiteral("退出码或 HTTP 状态码（比较值）"), edit);
        readers_.append({"a", [this, edit](QString& error) {
            const QString result = edit->text().trimmed();
            static const QRegularExpression integer(QStringLiteral("^-?\\d+$"));
            if (!integer.match(result).hasMatch()) {
                error = QStringLiteral("退出码或状态码需要填写整数。");
                invalid_ = edit;
                ownInvalid_ = true;
                return QString();
            }
            return result;
        }});
        return;
    }
    if (t == "var") {
        addLineField("a", QStringLiteral("比较值"), value, QStringLiteral("要比较的文本，可以包含 {变量名}"), false, false, false);
        addLineField("b", QStringLiteral("变量名 *"), source("b"), QStringLiteral("例如 输出"), true, false, true);
        return;
    }
    addLineField("a", t == QStringLiteral("结果") ? QStringLiteral("上一步结果（比较值）") : QStringLiteral("比较值"),
                 value, QStringLiteral("要比较的文本，可以包含 {变量名}"), false, false, false);
}

QJsonObject NodeEditor::read(QString& error, QWidget** bad)
{
    clearError();
    if (missing_ || unknown_) return original_;

    const bool sameStandard = !current_.pluginChoice && originalType_ == current_.id;
    QJsonObject result = sameStandard ? original_ : QJsonObject{};
    result.insert("type", current_.id);
    if (current_.pluginChoice) {
        const bool samePlugin = originalType_ == QStringLiteral("plugin") && originalPlugin_ == current_.plugin &&
                                originalId_ == current_.pluginId;
        if (!samePlugin) result = QJsonObject{{"type", QStringLiteral("plugin")}};
        if (pluginReader_) {
            QString pluginError;
            QWidget* pluginBad = nullptr;
            if (!pluginReader_(result, pluginError, &pluginBad)) {
                error = pluginError;
                if (bad) *bad = pluginBad ? pluginBad : invalidWidget();
                if (ownInvalid_) setOwnError(error, invalid_);
                return {};
            }
        } else {
            result.insert("plugin", current_.plugin);
            result.insert("id", current_.pluginId);
            result.insert("args", samePlugin ? original_.value("args").toObject() : QJsonObject{});
        }
    }
    for (const auto& reader : readers_) {
        const QString value = reader.read(error);
        if (!error.isEmpty()) {
            if (ownInvalid_) setOwnError(error, invalid_);
            if (bad) *bad = invalidWidget();
            return {};
        }
        result.insert(reader.key, value);
    }
    if (!tests_) {
        if (current_.id == "if" || current_.id == "loop") {
            QString childError;
            QWidget* childBad = nullptr;
            const QJsonArray steps = stepsFlow_->read(childError, &childBad);
            if (!childError.isEmpty()) {
                error = childError;
                invalid_ = childBad;
                if (bad) *bad = childBad ? childBad : invalidWidget();
                return {};
            }
            result.insert("steps", steps);
        }
        if (current_.id == "if") {
            QString childError;
            QWidget* childBad = nullptr;
            const QJsonArray tests = testsFlow_->read(childError, &childBad);
            if (!childError.isEmpty()) {
                error = childError;
                invalid_ = childBad;
                if (bad) *bad = childBad ? childBad : invalidWidget();
                return {};
            }
            result.insert("tests", tests);
            childError.clear();
            childBad = nullptr;
            const QJsonArray otherwise = elseFlow_->read(childError, &childBad);
            if (!childError.isEmpty()) {
                error = childError;
                invalid_ = childBad;
                if (bad) *bad = childBad ? childBad : invalidWidget();
                return {};
            }
            result.insert("else", otherwise);
        }
    } else if (current_.id == "all" || current_.id == "any" || current_.id == "not") {
        QString childError;
        QWidget* childBad = nullptr;
        const QJsonArray tests = testsFlow_->read(childError, &childBad);
        if (!childError.isEmpty()) {
            error = childError;
            invalid_ = childBad;
            if (bad) *bad = childBad ? childBad : invalidWidget();
            return {};
        }
        result.insert("tests", tests);
    }
    return result;
}

QString triggerLabel(const QJsonObject& spec, const QString& fallback)
{
    return spec.value("name").toString().isEmpty() ? fallback : spec.value("name").toString();
}
} // namespace

namespace AutomationEditor
{
struct RuleEditor::Impl
{
    Impl(RuleEditor* owner, const QJsonArray& pluginList) : q(owner), plugins(pluginList) {}

    RuleEditor* q;
    QJsonArray plugins;
    ReminderRule original;
    QJsonObject flowOriginal;
    bool dirty = false;
    bool loading = false;
    bool isNew = false;
    bool backVisible = false;
    bool runEnabled = true;

    ElaPushButton* back = nullptr;
    ElaLineEdit* name = nullptr;
    ElaToggleSwitch* enabled = nullptr;
    ElaPushButton* run = nullptr;
    ElaPushButton* more = nullptr;
    ElaMenu* moreMenu = nullptr;
    ElaText* dirtyLabel = nullptr;
    ElaPushButton* discard = nullptr;
    ElaPushButton* save = nullptr;
    QWidget* footer = nullptr;
    ElaText* error = nullptr;
    ElaScrollArea* scroll = nullptr;
    QWidget* content = nullptr;

    ElaComboBox* event = nullptr;
    int lastEventIndex = -1;
    QWidget* eventParams = nullptr;
    QVBoxLayout* eventParamsLayout = nullptr;
    std::function<void(QJsonObject&, QString&, QWidget**)> readTrigger;
    QWidget* triggerBad = nullptr;

    std::array<ElaCheckBox*, 7> days{};
    QWidget* daysHost = nullptr;
    ElaComboBox* course = nullptr;
    ElaComboBox* subject = nullptr;
    ElaSpinBox* period = nullptr;
    QWidget* subjectRow = nullptr;
    QWidget* periodRow = nullptr;

    ElaComboBox* timing = nullptr;
    QWidget* timingRow = nullptr;
    ElaComboBox* direction = nullptr;
    ElaSpinBox* minutes = nullptr;
    QWidget* offsetRow = nullptr;
    TimePicker* time = nullptr;
    QWidget* timeRow = nullptr;

    FlowEditor* steps = nullptr;

    QString currentEventId() const
    {
        if (!event) return {};
        const auto spec = event->currentData().toJsonObject();
        return spec.isEmpty() ? event->currentData().toString() : QStringLiteral("plugin");
    }

    struct EventSelection
    {
        QString id;
        QString plugin;
        QString pluginId;
        QJsonObject spec;
        bool missing = false;
    };

    EventSelection selection() const
    {
        EventSelection result;
        const auto spec = event->currentData().toJsonObject();
        if (spec.isEmpty()) {
            result.id = event->currentData().toString();
            return result;
        }
        result.id = QStringLiteral("plugin");
        result.spec = spec;
        result.missing = spec.value("missing").toBool();
        result.plugin = spec.value("plugin").toString();
        result.pluginId = spec.value("id").toString();
        return result;
    }

    void markDirty()
    {
        if (!loading) q->setDirty(true);
    }

    void showError(const QString& message)
    {
        error->setText(message);
        error->setVisible(!message.isEmpty());
    }

    void ensureVisible(QWidget* widget)
    {
        if (!widget || !scroll) return;
        QPointer<QWidget> safe(widget);
        QTimer::singleShot(0, q, [this, safe] {
            if (!safe || !scroll) return;
            QWidget* viewport = scroll->viewport();
            const QPoint point = safe->mapTo(viewport, QPoint(0, 0));
            scroll->ensureVisible(point.x(), point.y(), 24, 80);
            if (safe->isEnabled()) safe->setFocus();
        });
    }

    void buildContent();
    void rebuildEventParams(bool keepSelection);
    void buildFlow();
    void updateCourseRows();
    void updateTimingRows();
    void eventChanged(int index);
    bool read(ReminderRule& result, QString& message, QWidget** bad);
};

void RuleEditor::Impl::buildContent()
{
    if (QWidget* old = scroll->takeWidget()) {
        old->hide();
        old->deleteLater();
    }
    content = nullptr;
    event = nullptr;
    eventParams = nullptr;
    eventParamsLayout = nullptr;
    lastEventIndex = -1;
    scroll->verticalScrollBar()->setValue(0);
    content = new QWidget(scroll);
    content->setObjectName(QStringLiteral("automationRuleContent"));
    auto* layout = new QVBoxLayout(content);
    layout->setContentsMargins(2, 2, 8, 12);
    layout->setSpacing(14);
    scroll->setWidget(content);
    content->setAutoFillBackground(false);

    auto beginCard = [&] {
        auto* area = new ElaScrollPageArea(content);
        configureCard(area);
        auto* body = new QVBoxLayout(area);
        configureCardLayout(body);
        body->setContentsMargins(14, 12, 14, 12);
        body->setSpacing(10);
        layout->addWidget(area);
        return body;
    };

    // Trigger card.
    {
        auto* body = beginCard();
        auto* title = text(QStringLiteral("当事件触发时"), content, 15);
        setTextWeight(title, QFont::Medium);
        body->addWidget(title);
        event = new ElaComboBox(content);
        event->setObjectName(QStringLiteral("automationEventType"));
        event->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
        event->setMinimumContentsLength(10);
        const QString originalEvent = flowOriginal.value("event").toString();
        for (const auto& option : Automation::events()) event->addItem(option.label, option.id);
        int selected = -1;
        for (const auto& value : plugins) {
            const auto obj = value.toObject();
            if (obj.value("automation").toString() != "trigger") continue;
            if (originalEvent == "plugin" && flowOriginal.value("plugin") == obj.value("plugin") &&
                flowOriginal.value("id") == obj.value("id"))
                selected = event->count();
            event->addItem(QStringLiteral("插件 · ") + obj.value("name").toString() + QStringLiteral(" · ") +
                               obj.value("plugin").toString(), obj);
        }
        if (selected < 0) {
            selected = event->findData(originalEvent);
            if (selected < 0 && originalEvent == "plugin") {
                selected = event->count();
                event->addItem(QStringLiteral("插件不可用 · %1/%2")
                                   .arg(flowOriginal.value("plugin").toString(), flowOriginal.value("id").toString()),
                               QJsonObject{{"missing", true},
                                           {"plugin", flowOriginal.value("plugin")},
                                           {"id", flowOriginal.value("id")}});
            }
        }
        event->setCurrentIndex(qMax(0, selected));
        lastEventIndex = event->currentIndex();
        body->addWidget(fieldBlock(content, QStringLiteral("触发事件"), event));
        eventParams = new QWidget(content);
        eventParamsLayout = new QVBoxLayout(eventParams);
        eventParamsLayout->setContentsMargins(0, 0, 0, 0);
        eventParamsLayout->setSpacing(10);
        body->addWidget(eventParams);
        connect(event, &ElaComboBox::currentIndexChanged, q, [this](int index) { eventChanged(index); });
        rebuildEventParams(false);
    }

    // Applicability filters.
    {
        auto* body = beginCard();
        auto* title = text(QStringLiteral("并且满足以下条件"), content, 15);
        setTextWeight(title, QFont::Medium);
        body->addWidget(title);
        auto* hint = text(QStringLiteral("星期和课程范围对这里的每一种触发都生效。"), content, 12);
        body->addWidget(hint);
        auto* weekdays = new QWidget(content);
        auto* dayLayout = new QVBoxLayout(weekdays);
        dayLayout->setContentsMargins(0, 0, 0, 0);
        dayLayout->setSpacing(6);
        auto* quick = new QHBoxLayout;
        quick->setSpacing(6);
        auto* workdays = compactButton(QStringLiteral("工作日"), weekdays);
        auto* everyDay = compactButton(QStringLiteral("每天"), weekdays);
        quick->addWidget(workdays);
        quick->addWidget(everyDay);
        quick->addStretch();
        dayLayout->addLayout(quick);
        auto* dayFlow = new QWidget(weekdays);
        auto* dayChips = new ElaFlowLayout(dayFlow, 0, 6, 6);
        dayChips->setIsAnimation(false);
        for (int i = 0; i < 7; ++i) {
            days[i] = new ElaCheckBox(dayNames[i], dayFlow);
            days[i]->setChecked(original.weekdays.contains(i + 1));
            dayChips->addWidget(days[i]);
            connect(days[i], &ElaCheckBox::toggled, q, [this] { markDirty(); });
        }
        dayLayout->addWidget(dayFlow);
        daysHost = weekdays;
        addField(body, content, QStringLiteral("来源星期"), weekdays,
                 QStringLiteral("使用课表来源的星期，例如周六使用周一课表时按周一判断。"));
        connect(workdays, &ElaPushButton::clicked, q, [this] {
            for (int i = 0; i < 7; ++i) days[i]->setChecked(i < 5);
            markDirty();
        });
        connect(everyDay, &ElaPushButton::clicked, q, [this] {
            for (int i = 0; i < 7; ++i) days[i]->setChecked(true);
            markDirty();
        });

        course = new ElaComboBox(content);
        course->addItems({QStringLiteral("不限课程"), QStringLiteral("指定科目"), QStringLiteral("当天第 N 节课")});
        course->setCurrentIndex(int(original.course));
        connect(course, &ElaComboBox::currentIndexChanged, q, [this] {
            updateCourseRows();
            markDirty();
        });
        body->addWidget(fieldBlock(content, QStringLiteral("课程条件"), course));

        subjectRow = new QWidget(content);
        auto* subjectLayout = new QVBoxLayout(subjectRow);
        subjectLayout->setContentsMargins(0, 0, 0, 0);
        subject = new ElaComboBox(subjectRow);
        subject->addItem(QStringLiteral("请选择科目"), QString());
        for (const auto& item : ProfileManager::instance().profile().subjects)
            subject->addItem(item.name, item.name);
        int subjectIndex = subject->findData(original.subject);
        if (subjectIndex < 0 && !original.subject.isEmpty()) {
            subject->addItem(original.subject + QStringLiteral("（科目不存在）"), original.subject);
            subjectIndex = subject->count() - 1;
        }
        subject->setCurrentIndex(qMax(0, subjectIndex));
        connect(subject, &ElaComboBox::currentIndexChanged, q, [this] { markDirty(); });
        subjectLayout->addWidget(text(QStringLiteral("科目"), subjectRow, 12));
        subjectLayout->addWidget(subject);
        body->addWidget(subjectRow);

        periodRow = new QWidget(content);
        auto* periodLayout = new QVBoxLayout(periodRow);
        periodLayout->setContentsMargins(0, 0, 0, 0);
        period = new ElaSpinBox(periodRow);
        period->setRange(1, 999);
        period->setValue(original.period);
        period->setSuffix(QStringLiteral(" 节"));
        connect(period, &ElaSpinBox::valueChanged, q, [this] { markDirty(); });
        periodLayout->addWidget(text(QStringLiteral("节次"), periodRow, 12));
        periodLayout->addWidget(period);
        body->addWidget(periodRow);
        updateCourseRows();
    }

    buildFlow();
    layout->addStretch(1);
    content->show();
}

void RuleEditor::Impl::rebuildEventParams(bool fromUser)
{
    Q_UNUSED(fromUser);
    if (!eventParamsLayout) return;
    while (QLayoutItem* item = eventParamsLayout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    readTrigger = {};
    triggerBad = nullptr;
    timing = nullptr;
    timingRow = nullptr;
    direction = nullptr;
    minutes = nullptr;
    offsetRow = nullptr;
    time = nullptr;
    timeRow = nullptr;

    const auto chosen = selection();
    auto* host = eventParams;
    auto add = [&](const QString& label, QWidget* control, const QString& hint = {}) {
        addField(eventParamsLayout, host, label, control, hint);
    };
    if (chosen.missing) {
        eventParamsLayout->addWidget(text(QStringLiteral("这个插件触发器当前不可用，原有配置已完整保留。重新安装或启用插件后即可继续编辑；也可以更换触发事件。"),
                                          host, 12));
        readTrigger = [this, chosen](QJsonObject& flow, QString&, QWidget**) {
            if (flowOriginal.value("event").toString() == "plugin" &&
                flowOriginal.value("plugin").toString() == chosen.plugin &&
                flowOriginal.value("id").toString() == chosen.pluginId) {
                flow = flowOriginal;
                flow.remove("steps");
            } else {
                flow.insert("event", QStringLiteral("plugin"));
                flow.insert("plugin", chosen.plugin);
                flow.insert("id", chosen.pluginId);
                flow.insert("args", QJsonObject{});
            }
            return;
        };
        return;
    }
    if (chosen.id == "schedule") {
        timingRow = new QWidget(host);
        auto* timingLayout = new QVBoxLayout(timingRow);
        timingLayout->setContentsMargins(0, 0, 0, 0);
        timing = new ElaComboBox(timingRow);
        timing->addItems({QStringLiteral("固定时刻"), QStringLiteral("相对上课"), QStringLiteral("相对下课")});
        timing->setCurrentIndex(int(original.timing));
        connect(timing, &ElaComboBox::currentIndexChanged, q, [this] {
            updateTimingRows();
            markDirty();
        });
        timingLayout->addWidget(text(QStringLiteral("时间类型"), timingRow, 12));
        timingLayout->addWidget(timing);
        eventParamsLayout->addWidget(timingRow);

        timeRow = new QWidget(host);
        auto* timeLayout = new QVBoxLayout(timeRow);
        timeLayout->setContentsMargins(0, 0, 0, 0);
        time = new TimePicker(original.time, timeRow);
        connect(time, &TimePicker::timeChanged, q, [this](QTime) { markDirty(); });
        timeLayout->addWidget(text(QStringLiteral("固定时刻"), timeRow, 12));
        timeLayout->addWidget(time);
        eventParamsLayout->addWidget(timeRow);

        offsetRow = new QWidget(host);
        auto* offsetLayout = new QHBoxLayout(offsetRow);
        offsetLayout->setContentsMargins(0, 0, 0, 0);
        offsetLayout->setSpacing(8);
        direction = new ElaComboBox(offsetRow);
        direction->addItems({QStringLiteral("准点"), QStringLiteral("提前"), QStringLiteral("延后")});
        direction->setCurrentIndex(original.offsetMinutes == 0 ? 0 : original.offsetMinutes < 0 ? 1 : 2);
        minutes = new ElaSpinBox(offsetRow);
        minutes->setRange(1, 1439);
        minutes->setValue(qMax(1, qAbs(original.offsetMinutes)));
        minutes->setSuffix(QStringLiteral(" 分钟"));
        minutes->setEnabled(direction->currentIndex() != 0);
        connect(direction, &ElaComboBox::currentIndexChanged, q, [this] {
            minutes->setEnabled(direction->currentIndex() != 0);
            markDirty();
        });
        connect(minutes, &ElaSpinBox::valueChanged, q, [this] { markDirty(); });
        offsetLayout->addWidget(direction);
        offsetLayout->addWidget(minutes, 1);
        eventParamsLayout->addWidget(fieldBlock(host, QStringLiteral("相对上下课的时间"), offsetRow));
        updateTimingRows();
        readTrigger = [](QJsonObject&, QString&, QWidget**) {};
        return;
    }
    if (chosen.id == "date") {
        auto* date = new ElaCalendarPicker(host);
        QDate value = QDate::fromString(flowOriginal.value("event").toString() == "date" ? flowOriginal.value("a").toString() : QString(),
                                        Qt::ISODate);
        if (!value.isValid()) value = QDate::currentDate();
        date->setSelectedDate(value);
        connect(date, &ElaCalendarPicker::selectedDateChanged, q, [this](QDate) { markDirty(); });
        add(QStringLiteral("触发日期 *"), date);
        auto* timeHost = new QWidget(host);
        auto* timeLayout = new QVBoxLayout(timeHost);
        timeLayout->setContentsMargins(0, 0, 0, 0);
        time = new TimePicker(original.time, timeHost);
        connect(time, &TimePicker::timeChanged, q, [this](QTime) { markDirty(); });
        timeLayout->addWidget(text(QStringLiteral("固定时刻"), timeHost, 12));
        timeLayout->addWidget(time);
        eventParamsLayout->addWidget(timeHost);
        timeRow = timeHost;
        readTrigger = [date](QJsonObject& flow, QString&, QWidget**) {
            flow.insert("a", date->getSelectedDate().toString(Qt::ISODate));
            return;
        };
        return;
    }
    if (chosen.id == "interval") {
        auto* spin = new ElaSpinBox(host);
        spin->setRange(1, 86400);
        spin->setSuffix(QStringLiteral(" 秒"));
        spin->setValue(qBound(1, flowOriginal.value("event").toString() == "interval"
                                     ? flowOriginal.value("a").toString().toInt()
                                     : 60,
                              86400));
        connect(spin, &ElaSpinBox::valueChanged, q, [this] { markDirty(); });
        add(QStringLiteral("触发间隔"), spin);
        readTrigger = [spin](QJsonObject& flow, QString&, QWidget**) {
            flow.insert("a", QString::number(spin->value()));
            return;
        };
        return;
    }
    if (chosen.id == "opened" || chosen.id == "closed" || chosen.id == "fullscreen" || chosen.id == "manual") {
        const bool optional = chosen.id == "manual";
        const QString originalA = flowOriginal.value("event").toString() == chosen.id ? flowOriginal.value("a").toString() : QString();
        auto* edit = lineEdit(host, originalA,
                              chosen.id == "manual" ? QStringLiteral("例如 Ctrl+Alt+M（留空表示只能手动执行）")
                                                    : QStringLiteral("notepad.exe"),
                              [this] { markDirty(); });
        add(chosen.id == "manual" ? QStringLiteral("全局快捷键（可选）") : QStringLiteral("程序名（含 .exe） *"), edit);
        readTrigger = [this, edit, optional](QJsonObject& flow, QString& error, QWidget** bad) {
            const QString value = edit->text().trimmed();
            if (!optional && value.isEmpty()) {
                error = QStringLiteral("请填写程序名，例如 notepad.exe。");
                if (bad) *bad = edit;
                return;
            }
            flow.insert("a", value);
            return;
        };
        return;
    }
    if (chosen.id == "plugin") {
        const bool same = flowOriginal.value("event").toString() == "plugin" &&
                          flowOriginal.value("plugin").toString() == chosen.plugin &&
                          flowOriginal.value("id").toString() == chosen.pluginId;
        const QString description = chosen.spec.value("description").toString();
        if (!description.isEmpty()) eventParamsLayout->addWidget(text(description, host, 12));
        auto* args = new ArgsEditor(chosen.spec.value("inputSchema").toObject(),
                                    same ? flowOriginal.value("args").toObject() : QJsonObject{}, [this] { markDirty(); }, host);
        eventParamsLayout->addWidget(args);
        readTrigger = [chosen, args](QJsonObject& flow, QString& error, QWidget** bad) {
            QJsonObject values;
            QWidget* localBad = nullptr;
            if (!args->read(values, error, &localBad)) {
                if (bad) *bad = localBad ? localBad : args;
                return;
            }
            flow.insert("plugin", chosen.plugin);
            flow.insert("id", chosen.pluginId);
            flow.insert("args", values);
        };
        return;
    }
    // Events without parameters.
    readTrigger = [](QJsonObject&, QString&, QWidget**) {};
}

void RuleEditor::Impl::updateTimingRows()
{
    const int index = timing ? timing->currentIndex() : 0;
    if (timeRow) timeRow->setVisible(index == 0);
    if (offsetRow) offsetRow->setVisible(index != 0);
}

void RuleEditor::Impl::updateCourseRows()
{
    const int index = course ? course->currentIndex() : 0;
    if (subjectRow) subjectRow->setVisible(index == 1);
    if (periodRow) periodRow->setVisible(index == 2);
}

void RuleEditor::Impl::eventChanged(int index)
{
    if (loading || index < 0 || !event) return;
    if (index == lastEventIndex) return;
    lastEventIndex = index;
    rebuildEventParams(true);
    markDirty();
    showError({});
}

void RuleEditor::Impl::buildFlow()
{
    auto* label = text(QStringLiteral("触发后执行"), content, 16);
    setTextWeight(label, QFont::Medium);
    auto* layout = qobject_cast<QVBoxLayout*>(content->layout());
    if (!layout) return;
    layout->addWidget(label);
    auto* hint = text(QStringLiteral("动作按从上到下的顺序执行。可使用 {科目}、{节次}、{日期}、{时间}、{结果} 或 {变量名}。"),
                      content, 12);
    layout->addWidget(hint);
    steps = new FlowEditor(false, flowOriginal.value("steps").toArray(), plugins, 0, content);
    steps->setObjectName(QStringLiteral("automationSteps"));
    steps->onChanged = [this] { markDirty(); };
    layout->addWidget(steps);
}

bool RuleEditor::Impl::read(ReminderRule& result, QString& message, QWidget** bad)
{
    result = original;
    result.name = name->text().trimmed();
    result.enabled = enabled->getIsToggled();
    if (result.name.isEmpty()) {
        message = QStringLiteral("请填写规则名称。");
        if (bad) *bad = name;
        return false;
    }
    result.weekdays.clear();
    for (int i = 0; i < 7; ++i)
        if (days[i] && days[i]->isChecked()) result.weekdays.append(i + 1);
    if (result.weekdays.isEmpty()) {
        message = QStringLiteral("请至少选择一个来源星期。");
        if (bad) *bad = daysHost;
        return false;
    }
    result.course = ReminderRule::Course(course->currentIndex());
    result.subject = subject->currentData().toString();
    result.period = period->value();
    if (result.course == ReminderRule::Course::Subject && result.subject.isEmpty()) {
        message = QStringLiteral("请选择课程条件中的科目，或将课程条件改为“不限课程”。");
        if (bad) *bad = subject;
        return false;
    }
    if (timing && time) {
        result.timing = ReminderRule::Timing(timing->currentIndex());
        result.time = time->time();
        result.offsetMinutes = direction->currentIndex() == 0
                                   ? 0
                                   : minutes->value() * (direction->currentIndex() == 1 ? -1 : 1);
    } else if (time) {
        result.time = time->time();
    }

    const auto chosen = selection();
    QJsonObject flow;
    if (flowOriginal.value("event").toString() == chosen.id) {
        if (chosen.id != "plugin" || (flowOriginal.value("plugin").toString() == chosen.plugin &&
                                      flowOriginal.value("id").toString() == chosen.pluginId))
            flow = flowOriginal;
    }
    flow.remove("steps");
    flow.remove("legacy");
    flow.insert("version", 1);
    flow.insert("event", chosen.id);
    if (chosen.id != "plugin") {
        flow.remove("plugin");
        flow.remove("id");
        flow.remove("args");
    } else {
        flow.insert("plugin", chosen.plugin);
        flow.insert("id", chosen.pluginId);
        if (!flow.contains("args")) flow.insert("args", QJsonObject{});
    }
    QWidget* triggerInvalid = nullptr;
    QString triggerError;
    if (readTrigger) readTrigger(flow, triggerError, &triggerInvalid);
    if (!triggerError.isEmpty()) {
        message = triggerError;
        if (bad) *bad = triggerInvalid ? triggerInvalid : event;
        return false;
    }
    flow.remove("steps");
    flow.insert("version", 1);
    if (steps) {
        QString stepError;
        QWidget* stepBad = nullptr;
        const QJsonArray array = steps->read(stepError, &stepBad);
        if (!stepError.isEmpty()) {
            message = stepError;
            if (bad) *bad = stepBad ? stepBad : steps;
            return false;
        }
        if (array.isEmpty()) {
            message = QStringLiteral("请至少添加一个动作。");
            if (bad) *bad = steps;
            return false;
        }
        flow.insert("steps", array);
    }
    result.automation = flow;
    const QJsonArray stepArray = flow.value("steps").toArray();
    result.text.clear();
    if (flow.value("event").toString() == "schedule" && stepArray.size() == 1) {
        const auto only = stepArray.first().toObject();
        if (only.value("type").toString() == "notify" && only.value("b").toString().isEmpty() &&
            only.value("c").toString().isEmpty()) {
            result.text = only.value("a").toString();
            result.automation.insert("legacy", true);
        }
    }
    return true;
}

RuleEditor::RuleEditor(const QJsonArray& plugins, QWidget* parent) : QWidget(parent), d_(std::make_unique<Impl>(this, plugins))
{
    setObjectName(QStringLiteral("automationRuleEditor"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(8);

    auto* header = new QVBoxLayout;
    header->setSpacing(6);
    auto* top = new QHBoxLayout;
    top->setSpacing(8);
    d_->back = compactButton(QStringLiteral("返回列表"), this);
    d_->back->setObjectName(QStringLiteral("automationBackButton"));
    d_->name = new ElaLineEdit(this);
    d_->name->setObjectName(QStringLiteral("automationRuleName"));
    d_->name->setPlaceholderText(QStringLiteral("自动化名称"));
    d_->name->setClearButtonEnabled(true);
    top->addWidget(d_->back);
    top->addWidget(d_->name, 1);
    header->addLayout(top);

    auto* tools = new QHBoxLayout;
    tools->setSpacing(8);
    tools->addWidget(text(QStringLiteral("启用"), this, 12));
    d_->enabled = new ElaToggleSwitch(this);
    d_->enabled->setObjectName(QStringLiteral("automationRuleEnabled"));
    tools->addWidget(d_->enabled);
    tools->addStretch();
    d_->run = compactButton(QStringLiteral("手动执行"), this);
    d_->run->setObjectName(QStringLiteral("automationRuleRun"));
    d_->run->setToolTip(QStringLiteral("执行已保存且已启用的规则"));
    d_->more = compactButton(QStringLiteral("更多 ▾"), this);
    d_->more->setObjectName(QStringLiteral("automationRuleMore"));
    d_->moreMenu = new ElaMenu(d_->more);
    QAction* duplicate = d_->moreMenu->addAction(QStringLiteral("复制规则"));
    QAction* remove = d_->moreMenu->addAction(QStringLiteral("删除规则"));
    d_->more->setMenu(d_->moreMenu);
    tools->addWidget(d_->run);
    tools->addWidget(d_->more);
    header->addLayout(tools);
    root->addLayout(header);

    d_->error = text({}, this, 12);
    d_->error->setObjectName(QStringLiteral("automationRuleError"));
    d_->error->setWordWrap(true);
    d_->error->hide();
    root->addWidget(d_->error);

    d_->scroll = new ElaScrollArea(this);
    d_->scroll->setObjectName(QStringLiteral("automationRuleScroll"));
    d_->scroll->setWidgetResizable(true);
    d_->scroll->setFrameShape(QFrame::NoFrame);
    d_->scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    d_->scroll->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    d_->scroll->setStyleSheet(QStringLiteral("#automationRuleScroll { background: transparent; border: 0; }"));
    d_->scroll->viewport()->setAutoFillBackground(false);
    enableTouchScrolling(d_->scroll);
    root->addWidget(d_->scroll, 1);

    d_->footer = new QWidget(this);
    d_->footer->setObjectName(QStringLiteral("automationSaveBar"));
    auto* footer = new QHBoxLayout(d_->footer);
    footer->setContentsMargins(0, 4, 0, 0);
    footer->setSpacing(8);
    d_->dirtyLabel = text(QStringLiteral("有未保存的修改"), d_->footer, 12);
    d_->dirtyLabel->setObjectName(QStringLiteral("automationDirtyLabel"));
    footer->addWidget(d_->dirtyLabel, 1);
    d_->discard = compactButton(QStringLiteral("放弃"), d_->footer);
    d_->discard->setObjectName(QStringLiteral("automationDiscardButton"));
    d_->save = compactButton(QStringLiteral("保存"), d_->footer, true);
    d_->save->setObjectName(QStringLiteral("automationSaveButton"));
    footer->addWidget(d_->discard);
    footer->addWidget(d_->save);
    d_->footer->hide();
    root->addWidget(d_->footer);

    connect(d_->name, &ElaLineEdit::textEdited, this, [this] {
        d_->markDirty();
        d_->showError({});
    });
    connect(d_->enabled, &ElaToggleSwitch::toggled, this, [this](bool) {
        if (d_->loading) return;
        d_->markDirty();
        if (onEnabledEdited) onEnabledEdited();
    });
    connect(d_->back, &ElaPushButton::clicked, this, [this] { if (onBack) onBack(); });
    connect(d_->run, &ElaPushButton::clicked, this, [this] { if (onRun) onRun(); });
    connect(duplicate, &QAction::triggered, this, [this] { if (onDuplicate) onDuplicate(); });
    connect(remove, &QAction::triggered, this, [this] { if (onDelete) onDelete(); });
    connect(d_->discard, &ElaPushButton::clicked, this, [this] { if (onDiscard) onDiscard(); });
    connect(d_->save, &ElaPushButton::clicked, this, [this] {
        ReminderRule value;
        QString error;
        QWidget* bad = nullptr;
        if (!d_->read(value, error, &bad)) {
            d_->showError(error);
            d_->ensureVisible(bad);
            return;
        }
        d_->showError({});
        QString saveError;
        if (onSave) saveError = onSave(value);
        if (!saveError.isEmpty()) {
            d_->showError(saveError);
            return;
        }
        markSaved(value);
        d_->showError({});
        d_->scroll->verticalScrollBar()->setValue(0);
    });
}

RuleEditor::~RuleEditor() = default;

void RuleEditor::load(const ReminderRule& rule, bool isNew, bool dirty)
{
    d_->original = rule;
    d_->flowOriginal = Automation::flow(rule);
    d_->isNew = isNew;
    d_->loading = true;
    d_->name->setText(rule.name);
    d_->enabled->setIsToggled(rule.enabled);
    d_->buildContent();
    d_->loading = false;
    d_->showError({});
    setDirty(dirty);
    d_->back->setVisible(d_->backVisible);
    d_->run->setEnabled(d_->runEnabled);
}

ReminderRule RuleEditor::readRule(QString* error, QWidget** invalid) const
{
    ReminderRule result;
    QString message;
    if (!d_->read(result, message, invalid)) {
        if (error) *error = message;
        return {};
    }
    if (error) error->clear();
    return result;
}

bool RuleEditor::isDirty() const { return d_->dirty; }
bool RuleEditor::isNew() const { return d_->isNew; }
bool RuleEditor::enabledValue() const { return d_->enabled->getIsToggled(); }

void RuleEditor::markSaved(const ReminderRule& rule)
{
    // Rebuild from the committed rule so every nested card uses the saved
    // object as its preservation base for the next edit.
    load(rule, false, false);
    d_->showError({});
}

void RuleEditor::setDirty(bool dirty)
{
    d_->dirty = dirty;
    d_->footer->setVisible(dirty);
}

void RuleEditor::setBackVisible(bool visible)
{
    d_->backVisible = visible;
    d_->back->setVisible(visible);
}

void RuleEditor::setRunEnabled(bool enabled)
{
    d_->runEnabled = enabled;
    d_->run->setEnabled(enabled);
}

void RuleEditor::setEnabledFromList(bool enabled)
{
    if (d_->enabled->getIsToggled() == enabled) return;
    QSignalBlocker blocker(d_->enabled);
    d_->enabled->setIsToggled(enabled);
}

void RuleEditor::showError(const QString& message)
{
    d_->showError(message);
}

void RuleEditor::clearError()
{
    d_->showError({});
}

void RuleEditor::focusName()
{
    d_->name->setFocus();
    d_->name->selectAll();
}

void RuleEditor::resizeEvent(QResizeEvent* event)
{
    QWidget::resizeEvent(event);
}
} // namespace AutomationEditor
