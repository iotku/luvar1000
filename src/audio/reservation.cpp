#include "reservation.h"
#include "source.h"

#include <dbus/dbus.h>

#include <atomic>
#include <cstring>
#include <thread>

namespace lv::audio {
namespace {

constexpr const char* kInterface = "org.freedesktop.ReserveDevice1";
constexpr const char* kProperties = "org.freedesktop.DBus.Properties";
constexpr dbus_int32_t kPriority = 20; // sound servers use less than 0

struct Unref { void operator()(DBusMessage* m) const { dbus_message_unref(m); } };
using Message = std::unique_ptr<DBusMessage, Unref>;

} // namespace

struct Reservation::Impl {
    DBusConnection* bus = nullptr;
    std::string name, path;
    std::atomic<bool> stop{false};
    std::thread thread;

    ~Impl() {
        stop = true;
        if (thread.joinable()) thread.join();
        if (!bus) return;
        dbus_connection_close(bus); // also gives the name back
        dbus_connection_unref(bus);
    }

    bool own(unsigned flags) {
        const int r = dbus_bus_request_name(bus, name.c_str(), flags | DBUS_NAME_FLAG_DO_NOT_QUEUE, nullptr);
        return r == DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER || r == DBUS_REQUEST_NAME_REPLY_ALREADY_OWNER;
    }

    bool askHolder() {
        Message m(dbus_message_new_method_call(name.c_str(), path.c_str(), kInterface, "RequestRelease"));
        dbus_message_append_args(m.get(), DBUS_TYPE_INT32, &kPriority, DBUS_TYPE_INVALID);
        Message reply(dbus_connection_send_with_reply_and_block(bus, m.get(), 5000, nullptr));
        dbus_bool_t released = FALSE;
        return reply && dbus_message_get_args(reply.get(), nullptr, DBUS_TYPE_BOOLEAN, &released, DBUS_TYPE_INVALID) && released;
    }

    static void value(DBusMessageIter& out, const char* property) {
        const bool number = !strcmp(property, "Priority");
        const char* text = !strcmp(property, "ApplicationName") ? APP_NAME : "";
        DBusMessageIter v;
        dbus_message_iter_open_container(&out, DBUS_TYPE_VARIANT, number ? "i" : "s", &v);
        if (number) dbus_message_iter_append_basic(&v, DBUS_TYPE_INT32, &kPriority);
        else dbus_message_iter_append_basic(&v, DBUS_TYPE_STRING, &text);
        dbus_message_iter_close_container(&out, &v);
    }

    static DBusHandlerResult answer(DBusConnection* bus, DBusMessage* m, void*) {
        Message reply;
        const char *interface = nullptr, *property = nullptr;
        if (dbus_message_is_method_call(m, kInterface, "RequestRelease")) {
            const dbus_bool_t no = FALSE; // we are playing
            reply.reset(dbus_message_new_method_return(m));
            dbus_message_append_args(reply.get(), DBUS_TYPE_BOOLEAN, &no, DBUS_TYPE_INVALID);
        } else if (dbus_message_is_method_call(m, kProperties, "Get") &&
                   dbus_message_get_args(m, nullptr, DBUS_TYPE_STRING, &interface, DBUS_TYPE_STRING, &property, DBUS_TYPE_INVALID)) {
            DBusMessageIter out;
            reply.reset(dbus_message_new_method_return(m));
            dbus_message_iter_init_append(reply.get(), &out);
            value(out, property);
        } else if (dbus_message_is_method_call(m, kProperties, "GetAll")) {
            DBusMessageIter out, list;
            reply.reset(dbus_message_new_method_return(m));
            dbus_message_iter_init_append(reply.get(), &out);
            dbus_message_iter_open_container(&out, DBUS_TYPE_ARRAY, "{sv}", &list);
            for (const char* p : {"Priority", "ApplicationName", "ApplicationDeviceName"}) {
                DBusMessageIter entry;
                dbus_message_iter_open_container(&list, DBUS_TYPE_DICT_ENTRY, nullptr, &entry);
                dbus_message_iter_append_basic(&entry, DBUS_TYPE_STRING, &p);
                value(entry, p);
                dbus_message_iter_close_container(&list, &entry);
            }
            dbus_message_iter_close_container(&out, &list);
        } else {
            return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
        }
        dbus_connection_send(bus, reply.get(), nullptr);
        return DBUS_HANDLER_RESULT_HANDLED;
    }
};

Reservation::Reservation(int card) : impl_(std::make_unique<Impl>()) {
    dbus_threads_init_default();
    impl_->name = std::string(kInterface) + ".Audio" + std::to_string(card);
    impl_->path = "/org/freedesktop/ReserveDevice1/Audio" + std::to_string(card);
    impl_->bus = dbus_bus_get_private(DBUS_BUS_SESSION, nullptr);
    if (!impl_->bus) return;
    dbus_connection_set_exit_on_disconnect(impl_->bus, FALSE);

    static const DBusObjectPathVTable table = {nullptr, Impl::answer, nullptr, nullptr, nullptr, nullptr};
    dbus_connection_register_object_path(impl_->bus, impl_->path.c_str(), &table, nullptr);
    if (!impl_->own(0) && !(impl_->askHolder() && impl_->own(DBUS_NAME_FLAG_REPLACE_EXISTING)))
        throw Error("another program is using the sound card and will not release it");
    impl_->thread = std::thread([i = impl_.get()] {
        while (!i->stop && dbus_connection_read_write_dispatch(i->bus, 100)) {}
    });
}

Reservation::~Reservation() = default;

} // namespace lv::audio
