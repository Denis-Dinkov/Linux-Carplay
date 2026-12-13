#include "bluez.h"

#include <gio/gio.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define AGENT_PATH "/io/github/DenisDinkov/CarLauncher/agent"
#define DEVICE "org.bluez.Device1"
#define ADAPTER "org.bluez.Adapter1"

typedef struct {
    bz_device d;
    gboolean named; /* has a Name of its own, not only an address */
} dev;

static struct {
    GDBusConnection *bus;
    const bz_ui *ui;
    char adapter[64];
    GHashTable *devs; /* object path -> dev */
    guint sig_added, sig_removed, sig_props, agent, idle;
    GDBusMethodInvocation *ask; /* a pairing question waiting for the driver */
    gboolean was_discoverable, running;
} B;

static void call(const char *path, const char *iface, const char *method, GVariant *args, int timeout_ms,
                 GAsyncReadyCallback cb, gpointer data) {
    g_dbus_connection_call(B.bus, "org.bluez", path, iface, method, args, NULL, G_DBUS_CALL_FLAGS_NONE, timeout_ms,
                           NULL, cb, data);
}

static void set_prop(const char *path, const char *iface, const char *prop, GVariant *v) {
    call(path, "org.freedesktop.DBus.Properties", "Set", g_variant_new("(ssv)", iface, prop, v), -1, NULL, NULL);
}

static gboolean changed_now(gpointer d) {
    (void)d;
    B.idle = 0;
    if (B.running && B.ui && B.ui->changed) B.ui->changed();
    return G_SOURCE_REMOVE;
}

/* a burst of property changes becomes one redraw */
static void changed_soon(void) {
    if (!B.idle) B.idle = g_timeout_add(350, changed_now, NULL);
}

static void dev_update(const char *path, GVariant *props) {
    dev *d = g_hash_table_lookup(B.devs, path);
    if (!d) {
        d = g_new0(dev, 1);
        snprintf(d->d.path, sizeof d->d.path, "%s", path);
        g_hash_table_insert(B.devs, g_strdup(path), d);
    }
    gboolean was_paired = d->d.paired, b;
    const char *s;
    if (g_variant_lookup(props, "Alias", "&s", &s)) snprintf(d->d.name, sizeof d->d.name, "%s", s);
    if (g_variant_lookup(props, "Name", "&s", &s)) d->named = TRUE;
    if (g_variant_lookup(props, "Paired", "b", &b)) d->d.paired = b;
    if (g_variant_lookup(props, "Connected", "b", &b)) d->d.connected = b;
    /* paired from the phone's side: trust it, so it reconnects by itself */
    if (d->d.paired && !was_paired && B.running) set_prop(path, DEVICE, "Trusted", g_variant_new_boolean(TRUE));
    changed_soon();
}

static void ifaces_added(const char *path, GVariant *ifaces) {
    GVariantIter it;
    const char *name;
    GVariant *props;
    g_variant_iter_init(&it, ifaces);
    while (g_variant_iter_next(&it, "{&s@a{sv}}", &name, &props)) {
        if (!strcmp(name, ADAPTER) && !B.adapter[0]) {
            snprintf(B.adapter, sizeof B.adapter, "%s", path);
            g_variant_lookup(props, "Discoverable", "b", &B.was_discoverable);
        }
        if (!strcmp(name, DEVICE)) dev_update(path, props);
        g_variant_unref(props);
    }
}

static void on_signal(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                      const char *signal, GVariant *p, gpointer d) {
    (void)c, (void)sender, (void)iface, (void)d;
    if (!strcmp(signal, "InterfacesAdded")) {
        const char *obj;
        GVariant *ifaces;
        g_variant_get(p, "(&o@a{sa{sv}})", &obj, &ifaces);
        ifaces_added(obj, ifaces);
        g_variant_unref(ifaces);
    } else if (!strcmp(signal, "InterfacesRemoved")) {
        const char *obj, **names;
        g_variant_get(p, "(&o^a&s)", &obj, &names);
        for (int i = 0; names[i]; i++)
            if (!strcmp(names[i], DEVICE) && g_hash_table_remove(B.devs, obj)) changed_soon();
        g_free(names);
    } else if (!strcmp(signal, "PropertiesChanged") && g_hash_table_contains(B.devs, path)) {
        GVariant *props;
        g_variant_get(p, "(&s@a{sv}@as)", NULL, &props, NULL);
        dev_update(path, props);
        g_variant_unref(props);
    }
}

/* ------------------------------------------------------------------------------------- pairing agent */
static const char agent_xml[] =
    "<node><interface name='org.bluez.Agent1'>"
    "<method name='Release'/>"
    "<method name='RequestPinCode'><arg type='o' direction='in'/><arg type='s' direction='out'/></method>"
    "<method name='DisplayPinCode'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='RequestPasskey'><arg type='o' direction='in'/><arg type='u' direction='out'/></method>"
    "<method name='DisplayPasskey'><arg type='o' direction='in'/><arg type='u' direction='in'/>"
    "<arg type='q' direction='in'/></method>"
    "<method name='RequestConfirmation'><arg type='o' direction='in'/><arg type='u' direction='in'/></method>"
    "<method name='RequestAuthorization'><arg type='o' direction='in'/></method>"
    "<method name='AuthorizeService'><arg type='o' direction='in'/><arg type='s' direction='in'/></method>"
    "<method name='Cancel'/>"
    "</interface></node>";

static const char *name_of(const char *path) {
    dev *d = g_hash_table_lookup(B.devs, path);
    return d && d->d.name[0] ? d->d.name : "устройство";
}

static void reject(GDBusMethodInvocation **inv) {
    if (*inv) g_dbus_method_invocation_return_dbus_error(*inv, "org.bluez.Error.Rejected", "Rejected");
    *inv = NULL;
}

static void agent_call(GDBusConnection *c, const char *sender, const char *path, const char *iface,
                       const char *method, GVariant *p, GDBusMethodInvocation *inv, gpointer d) {
    (void)c, (void)sender, (void)path, (void)iface, (void)d;
    const char *dev_path = NULL;
    guint32 passkey = 0;
    if (!strcmp(method, "RequestConfirmation") || !strcmp(method, "RequestAuthorization")) {
        if (!strcmp(method, "RequestConfirmation")) g_variant_get(p, "(&ou)", &dev_path, &passkey);
        else g_variant_get(p, "(&o)", &dev_path);
        reject(&B.ask);
        B.ask = inv;
        if (B.ui && B.ui->confirm) B.ui->confirm(name_of(dev_path), passkey);
        else reject(&B.ask);
    } else if (!strcmp(method, "RequestPinCode")) {
        g_dbus_method_invocation_return_value(inv, g_variant_new("(s)", "0000")); /* old headsets */
    } else if (!strcmp(method, "RequestPasskey")) {
        g_dbus_method_invocation_return_dbus_error(inv, "org.bluez.Error.Rejected", "No keyboard");
    } else {
        if (!strcmp(method, "Cancel") || !strcmp(method, "Release")) {
            if (B.ask && B.ui && B.ui->cancel) B.ui->cancel();
            reject(&B.ask);
        }
        g_dbus_method_invocation_return_value(inv, NULL); /* Display*, AuthorizeService (a paired device) */
    }
}

void bz_answer(gboolean yes) {
    if (!B.ask) return;
    if (yes) g_dbus_method_invocation_return_value(B.ask, NULL), B.ask = NULL;
    else reject(&B.ask);
}

/* ---------------------------------------------------------------------------------------------- start */
gboolean bz_running(void) { return B.running; }

gboolean bz_start(const bz_ui *ui) {
    if (B.running) return TRUE;
    B.ui = ui;
    if (!B.bus) B.bus = g_bus_get_sync(G_BUS_TYPE_SYSTEM, NULL, NULL);
    if (!B.bus) return FALSE;
    if (!B.devs) B.devs = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    g_hash_table_remove_all(B.devs);
    B.adapter[0] = 0;
    GVariant *r = g_dbus_connection_call_sync(B.bus, "org.bluez", "/", "org.freedesktop.DBus.ObjectManager",
                                              "GetManagedObjects", NULL, NULL, G_DBUS_CALL_FLAGS_NONE, 3000, NULL, NULL);
    if (!r) return FALSE;
    GVariantIter *objs;
    const char *path;
    GVariant *ifaces;
    g_variant_get(r, "(a{oa{sa{sv}}})", &objs);
    while (g_variant_iter_next(objs, "{&o@a{sa{sv}}}", &path, &ifaces)) {
        ifaces_added(path, ifaces);
        g_variant_unref(ifaces);
    }
    g_variant_iter_free(objs);
    g_variant_unref(r);
    if (!B.adapter[0]) return FALSE;
    B.running = TRUE;

    B.sig_added = g_dbus_connection_signal_subscribe(B.bus, "org.bluez", "org.freedesktop.DBus.ObjectManager",
                                                     "InterfacesAdded", NULL, NULL, 0, on_signal, NULL, NULL);
    B.sig_removed = g_dbus_connection_signal_subscribe(B.bus, "org.bluez", "org.freedesktop.DBus.ObjectManager",
                                                       "InterfacesRemoved", NULL, NULL, 0, on_signal, NULL, NULL);
    B.sig_props = g_dbus_connection_signal_subscribe(B.bus, "org.bluez", "org.freedesktop.DBus.Properties",
                                                     "PropertiesChanged", NULL, DEVICE, 0, on_signal, NULL, NULL);
    /* our agent while the page is open: a phone or headset asks the driver, not a hidden program */
    static GDBusNodeInfo *node;
    static const GDBusInterfaceVTable vt = {agent_call, NULL, NULL, {0}};
    if (!node) node = g_dbus_node_info_new_for_xml(agent_xml, NULL);
    B.agent = g_dbus_connection_register_object(B.bus, AGENT_PATH, node->interfaces[0], &vt, NULL, NULL, NULL);
    if (B.agent) {
        call("/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
             g_variant_new("(os)", AGENT_PATH, "DisplayYesNo"), -1, NULL, NULL);
        call("/org/bluez", "org.bluez.AgentManager1", "RequestDefaultAgent", g_variant_new("(o)", AGENT_PATH), -1,
             NULL, NULL);
    }
    set_prop(B.adapter, ADAPTER, "Pairable", g_variant_new_boolean(TRUE));
    /* visible for 3 minutes at a time (each visit again), so a crash never leaves it visible */
    set_prop(B.adapter, ADAPTER, "DiscoverableTimeout", g_variant_new_uint32(180));
    set_prop(B.adapter, ADAPTER, "Discoverable", g_variant_new_boolean(TRUE));
    call(B.adapter, ADAPTER, "StartDiscovery", NULL, -1, NULL, NULL);
    return TRUE;
}

void bz_stop(void) {
    if (!B.running) return;
    B.running = FALSE;
    if (B.ask && B.ui && B.ui->cancel) B.ui->cancel();
    reject(&B.ask);
    call(B.adapter, ADAPTER, "StopDiscovery", NULL, -1, NULL, NULL);
    if (!B.was_discoverable) set_prop(B.adapter, ADAPTER, "Discoverable", g_variant_new_boolean(FALSE));
    if (B.agent) {
        call("/org/bluez", "org.bluez.AgentManager1", "UnregisterAgent", g_variant_new("(o)", AGENT_PATH), -1, NULL,
             NULL);
        g_dbus_connection_unregister_object(B.bus, B.agent);
        B.agent = 0;
    }
    g_dbus_connection_signal_unsubscribe(B.bus, B.sig_added);
    g_dbus_connection_signal_unsubscribe(B.bus, B.sig_removed);
    g_dbus_connection_signal_unsubscribe(B.bus, B.sig_props);
    B.sig_added = B.sig_removed = B.sig_props = 0;
    if (B.idle) g_source_remove(B.idle), B.idle = 0;
}

/* ------------------------------------------------------------------------------------------- devices */
static int by_name(const void *a, const void *b) {
    const bz_device *x = a, *y = b;
    if (x->connected != y->connected) return y->connected - x->connected;
    return g_utf8_collate(x->name, y->name);
}

int bz_devices(bz_device *out, int max, gboolean paired) {
    int n = 0;
    if (!B.devs) return 0;
    GHashTableIter it;
    gpointer v;
    g_hash_table_iter_init(&it, B.devs);
    while (n < max && g_hash_table_iter_next(&it, NULL, &v)) {
        dev *d = v;
        if (d->d.paired == paired && (paired || d->named)) out[n++] = d->d;
    }
    qsort(out, n, sizeof *out, by_name);
    return n;
}

static void paired(GObject *src, GAsyncResult *res, gpointer path) {
    GError *e = NULL;
    GVariant *r = g_dbus_connection_call_finish(G_DBUS_CONNECTION(src), res, &e);
    if (r) g_variant_unref(r);
    if (e && g_dbus_error_is_remote_error(e)) {
        char *name = g_dbus_error_get_remote_error(e);
        if (name && g_str_has_suffix(name, "AlreadyExists")) g_clear_error(&e);
        g_free(name);
    }
    if (!e) {
        set_prop(path, DEVICE, "Trusted", g_variant_new_boolean(TRUE));
        call(path, DEVICE, "Connect", NULL, 30000, NULL, NULL);
    } else g_dbus_error_strip_remote_error(e);
    if (B.ui && B.ui->done) B.ui->done(name_of(path), e ? e->message : NULL);
    g_clear_error(&e);
    g_free(path);
}

void bz_pair(const char *path) {
    if (B.bus) call(path, DEVICE, "Pair", NULL, 90000, paired, g_strdup(path));
}

void bz_connect(const char *path, gboolean on) {
    if (B.bus) call(path, DEVICE, on ? "Connect" : "Disconnect", NULL, 30000, NULL, NULL);
}

void bz_forget(const char *path) {
    if (B.bus && B.adapter[0]) call(B.adapter, ADAPTER, "RemoveDevice", g_variant_new("(o)", path), -1, NULL, NULL);
}
