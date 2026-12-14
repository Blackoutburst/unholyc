// C++ side: one facade header gives the generated Shape and the hand-written Api.
#include "facade.hh"

int fromCpp() {
    Shape s(3);
    Api::It a = Api::create();
    Api::add(a, &s);
    return a.total + Api::version() + 1 - 0 * s.corners();
}
