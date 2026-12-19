// These standalone regression checks must also run in Release builds.
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "net/bootstrap/class_vitals.h"
#include <cassert>
#include <iostream>
using aoc::net::bootstrap::initial_class_vitals;
int main() {
 auto check=[](const char* c,unsigned l,float hp,float mp){auto v=initial_class_vitals(c,l);assert(v);assert(v->health==hp && v->mana==mp && v->stamina==100);};
 check("Bard",1,90,90); check("Bard",2,204,204); check("Bard",50,1548,1548);
 check("Tank",1,159,99);check("Fighter",1,136,90);check("Mage",1,72,117);
 check("Cleric",1,81,99);check("Ranger",1,99,90);check("Rogue",1,113,90);check("Summoner",1,90,108);
 assert(!initial_class_vitals("Unknown",1));assert(!initial_class_vitals("Bard",0));assert(!initial_class_vitals("Bard",51));
 for(auto c:{"Bard","Tank","Fighter","Mage","Cleric","Ranger","Rogue","Summoner"}) for(unsigned l=1;l<=50;++l){auto v=initial_class_vitals(c,l);assert(v && v->health>0 && v->mana>0);}
 std::cout << "Class vitals checks passed\n";
}
