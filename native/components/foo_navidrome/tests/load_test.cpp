// The finished component: loads, has its services, starts and ends
#include "player.h"
#include <SDK/contextmenu.h>
#include <SDK/initquit.h>
#include <SDK/menu.h>
#include <SDK/preferences_page.h>
#include <SDK/componentversion.h>
#include <dlfcn.h>
#include <set>

using namespace stand_in;

int main(int, char** arguments) {
    start();
    void* library = dlopen(arguments[1], RTLD_NOW | RTLD_LOCAL);
    if (!library) {
        std::fprintf(stderr, "%s\n", dlerror());
        return 1;
    }
    using entry = foobar2000_client* (*)(foobar2000_api*, void*);
    const auto get = reinterpret_cast<entry>(dlsym(library, "foobar2000_get_interface"));
    CHECK(get);
    auto* component = get(api(), nullptr);
    CHECK(component && component->get_version() == FOOBAR2000_TARGET_VERSION);
    component->set_library_path(arguments[1], "foo_navidrome");
    add_services(component->get_service_list());
    component->services_init(true);
    server = [](const asked&) { return reply{.status = 503}; };

    size_t versions = 0;
    for (auto v : componentversion::enumerate()) {
        pfc::string8 name, number;
        v->get_component_name(name);
        v->get_component_version(number);
        std::printf("%s %s\n", name.c_str(), number.c_str());
        ++versions;
    }
    CHECK(versions == 1);
    const auto count = [](const GUID& id) { return api()->service_enum_get_count(api()->service_enum_find_class(id)); };
    const struct { const char* name; GUID id; size_t least; } wanted[] = {
        {"input_entry", input_entry::class_guid, 1}, {"album_art_extractor", album_art_extractor::class_guid, 1}, {"filesystem", filesystem::class_guid, 1},
        {"initquit", initquit::class_guid, 5}, {"play_callback_static", play_callback_static::class_guid, 4}, {"contextmenu_item", contextmenu_item::class_guid, 3},
        {"mainmenu_commands", mainmenu_commands::class_guid, 3}, {"advconfig_entry", advconfig_entry::class_guid, 5}, {"dsp_entry", dsp_entry::class_guid, 1},
        {"dsp_config_callback", dsp_config_callback::class_guid, 1}, {"luvar::page", luvar::page::class_guid, 6},
        {"luvar::tree", luvar::tree::class_guid, 1}, {"luvar::text_panel", luvar::text_panel::class_guid, 1}};
    for (const auto& w : wanted) {
        const size_t n = count(w.id);
        std::printf("%-22s %zu\n", w.name, n);
        CHECK(n >= w.least);
    }
    for (auto what : initquit::enumerate()) what->on_init();
    for (const auto& name : missing) std::printf("asked for, not here: %s\n", name.c_str());
    for (auto what : initquit::enumerate()) what->on_quit();
    stop();
    component->services_init(false);
    if (!failures) std::puts("all good");
    std::fflush(stdout);
    std::_Exit(failures ? 1 : 0); // not unloaded: a player does not do that either
}
