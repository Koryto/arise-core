#ifdef NDEBUG
#undef NDEBUG
#endif
#include "world/experience.h"
#include <cassert>
#include <functional>
int main() {
 using namespace aoc::world;
 auto rejects=[](const std::function<void()>& f){bool failed=false;try{f();}catch(const std::invalid_argument&){failed=true;}assert(failed);};
 rejects([]{ExperienceCurve c({});});rejects([]{ExperienceCurve c({1,300});});rejects([]{ExperienceCurve c({0,300,300});});
 auto curve=std::make_shared<const ExperienceCurve>(std::vector<int64_t>{0,300,4000,11500});
 ExperienceProgress p(curve),other(curve);
 assert(p.snapshot().level==1 && p.snapshot().next_level==300);
 assert(!p.add_experience(0));assert(p.add_experience(299));assert(p.snapshot().level==1);
 assert(p.add_experience(1));assert(p.snapshot().level==2 && p.snapshot().level_start==300);
 assert(p.set_experience(11500));assert(p.snapshot().level==4 && !p.snapshot().next_level);
 assert(p.set_level(2));assert(p.snapshot().total==300);
 assert(other.snapshot().total==0);
 rejects([&]{p.add_experience(-1);});rejects([&]{p.set_experience(-1);});rejects([&]{p.set_level(0);});rejects([&]{p.set_level(5);});assert(p.snapshot().total==300);
 p.set_experience(INT64_MAX);rejects([&]{p.add_experience(1);});assert(p.snapshot().total==INT64_MAX);
 auto alternate=std::make_shared<const ExperienceCurve>(std::vector<int64_t>{0,10});
 ExperienceProgress custom(alternate);custom.add_experience(10);assert(custom.snapshot().level==2);
}
