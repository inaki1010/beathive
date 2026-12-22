#include "ui/smart_playlist_dialog.hpp"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>
#include <algorithm>

#include "ui/glyphs.hpp"
#include "ui/qt_util.hpp"

namespace bh::ui {

namespace {

enum class Kind { Text, Number, Date, YesNo };

Kind kind_of(RuleField f) {
  if (f <= RuleField::Codec) return Kind::Text;
  if (f == RuleField::DateAdded || f == RuleField::LastPlayed) return Kind::Date;
  if (f == RuleField::Loved) return Kind::YesNo;
  return Kind::Number;
}

std::vector<std::pair<RuleField, QString>> fields() {
  auto t = [](const char* s) { return QObject::tr(s); };
  return {{RuleField::Artist, t("Artist")},          {RuleField::AlbumArtist, t("Album artist")},
          {RuleField::Album, t("Album")},            {RuleField::Title, t("Title")},
          {RuleField::Genre, t("Genre")},            {RuleField::Year, t("Year")},
          {RuleField::Loved, t("Heart")},            {RuleField::Rating, t("Rating (stars)")},
          {RuleField::PlayCount, t("Times played")}, {RuleField::LastPlayed, t("Last played")},
          {RuleField::DateAdded, t("Date added")},   {RuleField::DurationSeconds, t("Length (seconds)")},
          {RuleField::BitrateKbps, t("Bitrate (kbps)")}, {RuleField::Codec, t("Format")},
          {RuleField::Composer, t("Composer")},      {RuleField::Comment, t("Comment")}};
}

std::vector<std::pair<RuleOp, QString>> ops(Kind k) {
  auto t = [](const char* s) { return QObject::tr(s); };
  switch (k) {
    case Kind::Text:
      return {{RuleOp::Is, t("is")}, {RuleOp::IsNot, t("is not")}, {RuleOp::Contains, t("contains")},
              {RuleOp::NotContains, t("doesn't contain")}, {RuleOp::StartsWith, t("starts with")}};
    case Kind::Number: return {{RuleOp::Equal, t("is")}, {RuleOp::Greater, t("is more than")}, {RuleOp::Less, t("is less than")}};
    case Kind::Date: return {{RuleOp::InLastDays, t("in the last")}, {RuleOp::NotInLastDays, t("not in the last")}};
    case Kind::YesNo: return {{RuleOp::Equal, t("is")}};
  }
  return {};
}

int find_data(const QComboBox* box, int value) { return std::max(0, box->findData(value)); }

}  // namespace

// One rule: field, comparison, value.
class RuleRow : public QWidget {
 public:
  RuleRow(const Condition& c, std::function<void()> changed, std::function<void(RuleRow*)> remove, QWidget* parent)
      : QWidget(parent), changed_(std::move(changed)) {
    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    field_ = new QComboBox(this);
    field_->setObjectName("rule_field");
    for (auto& [f, label] : fields()) field_->addItem(label, static_cast<int>(f));
    field_->setMaxVisibleItems(20);
    op_ = new QComboBox(this);
    op_->setObjectName("rule_op");
    op_->setMinimumWidth(130);
    values_ = new QStackedWidget(this);
    text_ = new QLineEdit(values_);
    text_->setObjectName("rule_text");
    number_ = new QSpinBox(values_);
    number_->setObjectName("rule_number");
    number_->setRange(0, 1'000'000);
    yes_ = new QComboBox(values_);
    yes_->addItem(QObject::tr("hearted"), 1);
    yes_->addItem(QObject::tr("not hearted"), 0);
    values_->addWidget(text_);
    values_->addWidget(number_);
    values_->addWidget(yes_);
    values_->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    auto* drop = new IconButton(Glyph::Close, 28, 14, this);
    drop->setToolTip(QObject::tr("Remove this rule"));
    lay->addWidget(field_);
    lay->addWidget(op_);
    lay->addWidget(values_, 1);
    lay->addWidget(drop);

    field_->setCurrentIndex(find_data(field_, static_cast<int>(c.field)));
    refresh();
    op_->setCurrentIndex(find_data(op_, static_cast<int>(c.op)));
    if (auto* s = std::get_if<std::string>(&c.value)) text_->setText(qs(*s));
    if (auto* n = std::get_if<std::int64_t>(&c.value)) {
      number_->setValue(static_cast<int>(std::clamp<std::int64_t>(*n, 0, 1'000'000)));
      yes_->setCurrentIndex(*n ? 0 : 1);
    }
    connect(field_, &QComboBox::currentIndexChanged, this, [this] {
      const Kind before = kind_;
      refresh();
      if (kind_ != before && kind_ == Kind::Date) number_->setValue(30);
      changed_();
    });
    connect(op_, &QComboBox::currentIndexChanged, this, [this] { changed_(); });
    connect(text_, &QLineEdit::textChanged, this, [this] { changed_(); });
    connect(number_, &QSpinBox::valueChanged, this, [this] { changed_(); });
    connect(yes_, &QComboBox::currentIndexChanged, this, [this] { changed_(); });
    connect(drop, &QAbstractButton::clicked, this, [this, remove] { remove(this); });
  }

  Condition value() const {
    Condition c;
    c.field = static_cast<RuleField>(field_->currentData().toInt());
    c.op = static_cast<RuleOp>(op_->currentData().toInt());
    switch (kind_) {
      case Kind::Text: c.value = stdstr(text_->text().trimmed()); break;
      case Kind::YesNo: c.value = std::int64_t{yes_->currentData().toInt()}; break;
      default: c.value = std::int64_t{number_->value()};
    }
    return c;
  }

 private:
  void refresh() {
    const auto f = static_cast<RuleField>(field_->currentData().toInt());
    const Kind k = kind_of(f);
    if (op_->count() == 0 || k != kind_) {
      const QSignalBlocker block(op_);
      op_->clear();
      for (auto& [o, label] : ops(k)) op_->addItem(label, static_cast<int>(o));
    }
    kind_ = k;
    values_->setCurrentWidget(k == Kind::Text ? static_cast<QWidget*>(text_) : k == Kind::YesNo ? static_cast<QWidget*>(yes_) : number_);
    number_->setSuffix(k == Kind::Date ? QObject::tr(" days") : QString());
  }

  std::function<void()> changed_;
  Kind kind_ = Kind::Text;
  QComboBox *field_, *op_, *yes_;
  QStackedWidget* values_;
  QLineEdit* text_;
  QSpinBox* number_;
};

std::vector<SmartPlaylistDialog::Template> SmartPlaylistDialog::templates() {
  using F = RuleField;
  using O = RuleOp;
  auto make = [](std::vector<Condition> c, SortField sort, bool desc, std::optional<int> limit) {
    AutoPlaylistSpec s;
    s.root.conditions = std::move(c);
    s.sort = sort;
    s.descending = desc;
    s.limit = limit;
    return s;
  };
  auto n = [](std::int64_t v) { return std::variant<std::string, std::int64_t>(v); };
  return {
      {tr("Hearts"), make({{F::Loved, O::Equal, n(1)}}, SortField::Artist, false, std::nullopt)},
      {tr("Most Played"), make({{F::PlayCount, O::Greater, n(0)}}, SortField::PlayCount, true, 100)},
      {tr("Forgotten Favourites"), make({{F::PlayCount, O::Greater, n(3)}, {F::LastPlayed, O::NotInLastDays, n(90)}}, SortField::PlayCount, true, 100)},
      {tr("Never Played"), make({{F::PlayCount, O::Equal, n(0)}}, SortField::Random, false, 100)},
      {tr("Fresh Arrivals"), make({{F::DateAdded, O::InLastDays, n(30)}}, SortField::DateAdded, true, std::nullopt)},
      {tr("Top Rated"), make({{F::Rating, O::Greater, n(3)}}, SortField::Rating, true, std::nullopt)},
  };
}

SmartPlaylistDialog::SmartPlaylistDialog(Preview preview, QWidget* parent)
    : SmartPlaylistDialog({}, AutoPlaylistSpec{{Match::All, {{RuleField::Genre, RuleOp::Is, std::string{}}}, {}}, SortField::Artist, false, {}},
                          std::move(preview), parent) {
  setWindowTitle(tr("New Smart Playlist"));
  name_->setText(tr("Smart Playlist"));
  name_->selectAll();
  auto* from = new QComboBox(this);
  from->setObjectName("smart_template");
  from->addItem(tr("Start from scratch"));
  const auto all = templates();
  for (auto& t : all) from->addItem(t.name);
  static_cast<QVBoxLayout*>(layout())->insertWidget(0, from);
  connect(from, &QComboBox::activated, this, [this, all](int i) {
    if (i <= 0) return;
    name_->setText(all[static_cast<std::size_t>(i) - 1].name);
    load(all[static_cast<std::size_t>(i) - 1].spec);
  });
}

SmartPlaylistDialog::SmartPlaylistDialog(const QString& name, const AutoPlaylistSpec& spec, Preview preview, QWidget* parent)
    : QDialog(parent), preview_(std::move(preview)) {
  setWindowTitle(tr("Edit Smart Playlist"));
  setObjectName("smart_playlist_dialog");
  setMinimumSize(600, 400);
  auto* lay = new QVBoxLayout(this);
  lay->setContentsMargins(20, 18, 20, 16);
  lay->setSpacing(10);

  auto* name_row = new QHBoxLayout;
  name_row->addWidget(new QLabel(tr("Name"), this));
  name_ = new QLineEdit(name, this);
  name_->setObjectName("smart_name");
  name_row->addWidget(name_, 1);
  lay->addLayout(name_row);

  auto* match_row = new QHBoxLayout;
  match_row->addWidget(new QLabel(tr("Songs that match"), this));
  match_ = new QComboBox(this);
  match_->addItem(tr("all"), static_cast<int>(Match::All));
  match_->addItem(tr("any"), static_cast<int>(Match::Any));
  match_row->addWidget(match_);
  match_row->addWidget(new QLabel(tr("of these rules:"), this));
  match_row->addStretch();
  lay->addLayout(match_row);

  auto* area = new QScrollArea(this);
  area->setWidgetResizable(true);
  area->setFrameShape(QFrame::NoFrame);
  auto* rows = new QWidget(area);
  auto* outer = new QVBoxLayout(rows);
  outer->setContentsMargins(0, 0, 6, 0);
  rows_layout_ = new QVBoxLayout;
  rows_layout_->setSpacing(6);
  outer->addLayout(rows_layout_);
  auto* add = new QPushButton(tr("Add Rule"), rows);
  add->setObjectName("rule_add");
  outer->addWidget(add, 0, Qt::AlignLeft);
  nested_note_ = new QLabel(tr("This playlist also has grouped rules, which are kept as they are."), rows);
  nested_note_->setObjectName("empty_hint");
  outer->addWidget(nested_note_);
  outer->addStretch();
  area->setWidget(rows);
  lay->addWidget(area, 1);

  auto* order_row = new QHBoxLayout;
  order_row->addWidget(new QLabel(tr("Order by"), this));
  sort_ = new QComboBox(this);
  for (auto& [f, label] : {std::pair{SortField::Artist, tr("Artist")}, {SortField::Album, tr("Album")}, {SortField::Title, tr("Title")},
                           {SortField::Year, tr("Year")}, {SortField::Rating, tr("Rating")}, {SortField::PlayCount, tr("Times played")},
                           {SortField::LastPlayed, tr("Last played")}, {SortField::DateAdded, tr("Date added")},
                           {SortField::Duration, tr("Length")}, {SortField::Random, tr("Random")}})
    sort_->addItem(label, static_cast<int>(f));
  order_ = new QComboBox(this);
  order_->addItem(tr("Ascending"), false);
  order_->addItem(tr("Descending"), true);
  limited_ = new QCheckBox(tr("At most"), this);
  limit_ = new QSpinBox(this);
  limit_->setRange(1, 100'000);
  limit_->setValue(100);
  limit_->setSuffix(tr(" songs"));
  order_row->addWidget(sort_);
  order_row->addWidget(order_);
  order_row->addSpacing(16);
  order_row->addWidget(limited_);
  order_row->addWidget(limit_);
  order_row->addStretch();
  lay->addLayout(order_row);

  result_ = new QLabel(this);
  result_->setObjectName("smart_preview");
  auto* buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, this);
  save_ = buttons->button(QDialogButtonBox::Save);
  save_->setProperty("accent", true);
  auto* bottom = new QHBoxLayout;
  bottom->addWidget(result_, 1);
  bottom->addWidget(buttons);
  lay->addLayout(bottom);

  timer_.setSingleShot(true);
  timer_.setInterval(180);
  connect(&timer_, &QTimer::timeout, this, [this] { result_->setText(preview_ ? preview_(this->spec()) : QString()); });
  connect(add, &QPushButton::clicked, this, [this] {
    add_row({RuleField::Artist, RuleOp::Is, std::string{}});
    changed();
  });
  for (auto* box : {match_, sort_, order_}) connect(box, &QComboBox::currentIndexChanged, this, &SmartPlaylistDialog::changed);
  connect(limited_, &QCheckBox::toggled, this, &SmartPlaylistDialog::changed);
  connect(limit_, &QSpinBox::valueChanged, this, &SmartPlaylistDialog::changed);
  connect(name_, &QLineEdit::textChanged, this, [this] { save_->setEnabled(!name_->text().trimmed().isEmpty()); });
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  load(spec);
}

RuleRow* SmartPlaylistDialog::add_row(const Condition& c) {
  auto* row = new RuleRow(c, [this] { changed(); }, [this](RuleRow* r) {
    std::erase(rows_, r);
    r->hide();
    r->deleteLater();  // it is on the call stack: its button was clicked
    changed();
  }, this);
  rows_.push_back(row);
  rows_layout_->addWidget(row);
  return row;
}

void SmartPlaylistDialog::load(const AutoPlaylistSpec& spec) {
  for (auto* r : rows_) delete r;
  rows_.clear();
  nested_ = spec.root.children;
  nested_note_->setVisible(!nested_.empty());
  match_->setCurrentIndex(find_data(match_, static_cast<int>(spec.root.match)));
  for (const auto& c : spec.root.conditions) add_row(c);
  sort_->setCurrentIndex(find_data(sort_, static_cast<int>(spec.sort)));
  order_->setCurrentIndex(spec.descending ? 1 : 0);
  limited_->setChecked(spec.limit.has_value());
  if (spec.limit) limit_->setValue(*spec.limit);
  changed();
}

void SmartPlaylistDialog::changed() {
  limit_->setEnabled(limited_->isChecked());
  order_->setEnabled(static_cast<SortField>(sort_->currentData().toInt()) != SortField::Random);
  timer_.start();
}

QString SmartPlaylistDialog::name() const { return name_->text().trimmed(); }

AutoPlaylistSpec SmartPlaylistDialog::spec() const {
  AutoPlaylistSpec s;
  s.root.match = static_cast<Match>(match_->currentData().toInt());
  for (const auto* r : rows_) s.root.conditions.push_back(r->value());
  s.root.children = nested_;
  s.sort = static_cast<SortField>(sort_->currentData().toInt());
  s.descending = order_->currentData().toBool();
  if (limited_->isChecked()) s.limit = limit_->value();
  return s;
}

}  // namespace bh::ui
