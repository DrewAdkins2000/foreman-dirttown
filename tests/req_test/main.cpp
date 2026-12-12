#include "../../src/core/manager.h"
#include <cstdio>
using namespace dtmm;
int main() {
    for (int id : {110, 104, 139, 178}) {
        nexus::ModDetails d; std::string err;
        if (!nexus::GetMod(id, d, &err)) { printf("%d: %s\n", id, err.c_str()); continue; }
        auto r = RequiredModsFromDescription(d.descriptionBBCode, id);
        printf("%d %s: listed=", id, d.name.c_str());
        for (auto& x : d.requirements) printf("%d ", x.modId);
        printf(" description=");
        for (int x : r) printf("%d ", x);
        printf("\n");
    }
}
