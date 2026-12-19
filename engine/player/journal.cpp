#include "engine/player/journal.h"

namespace engine {
namespace player {

namespace {
struct CatName { JournalCat cat; const char* name; };
const CatName kCats[] = {
    {JournalCat::Recipe, "recipe"},     {JournalCat::Craft, "craft"},
    {JournalCat::Discovery, "discovery"}, {JournalCat::Build, "build"},
    {JournalCat::Death, "death"},       {JournalCat::Combat, "combat"},
    {JournalCat::Milestone, "milestone"},  {JournalCat::Skill, "skill"},
    {JournalCat::Dialogue, "dialogue"},
};
}  // namespace

const char* journal_cat_name(JournalCat c) {
    for (const CatName& k : kCats)
        if (k.cat == c) return k.name;
    return "milestone";
}

JournalCat journal_cat_from(const std::string& name) {
    for (const CatName& k : kCats)
        if (name == k.name) return k.cat;
    return JournalCat::Milestone;
}

void Journal::add(double game_s, JournalCat cat, const std::string& text,
                  const std::string& subject, bool toast) {
    if (text.empty()) return;
    JournalEntry e;
    e.game_seconds = game_s;
    e.cat = cat;
    e.text = text;
    e.subject = subject;
    e.toast = toast;
    e_.push_back(e);
    if (e_.size() > kMax) e_.erase(e_.begin(), e_.begin() + long(e_.size() - kMax));
    if (toast) toasts_.push_back(e);
}

void Journal::restore(const JournalEntry& e) {
    if (e.text.empty()) return;
    e_.push_back(e);
    if (e_.size() > kMax) e_.erase(e_.begin(), e_.begin() + long(e_.size() - kMax));
}

void Journal::clear() {
    e_.clear();
    toasts_.clear();
}

std::vector<JournalEntry> Journal::take_toasts() {
    std::vector<JournalEntry> t;
    t.swap(toasts_);
    return t;
}

}  // namespace player
}  // namespace engine
