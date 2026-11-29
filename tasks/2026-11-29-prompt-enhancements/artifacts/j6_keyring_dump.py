#!/usr/bin/env python3
"""Read the Antigravity OAuth token from the GNOME keyring and write it to
~/.gemini/antigravity-cli/antigravity-oauth-token (never prints the token)."""
import json, os, sys
import dbus

bus = dbus.SessionBus()
svc = bus.get_object("org.freedesktop.secrets", "/org/freedesktop/secrets")
secrets = dbus.Interface(svc, "org.freedesktop.Secret.Service")
session = secrets.OpenSession("plain", dbus.String("", variant_level=1))[1]
session_path = str(session)

def variant_dict(d):
    return dbus.Dictionary({dbus.String(k): dbus.String(v) for k, v in d.items()},
                           signature="ss")

# List all items, find ones whose attributes mention antigravity/gemini.
items = secrets.SearchItems(variant_dict({"service": "gemini"}))[0]
print("service=gemini items:", len(items))
found = None
for path in items:
    item = bus.get_object("org.freedesktop.secrets", path)
    props = dbus.Interface(item, "org.freedesktop.DBus.Properties")
    attrs = props.Get("org.freedesktop.Secret.Item", "Attributes")
    label = props.Get("org.freedesktop.Secret.Item", "Label")
    print(" item:", path, "label=", label, "attrs=", dict(attrs))
    if dict(attrs).get("username") == "antigravity":
        found = item
if found is None:
    # Fall back to a full search by attributes.
    items = secrets.SearchItems(variant_dict({}))[0]
    print("total items:", len(items))
    for path in items:
        item = bus.get_object("org.freedesktop.secrets", path)
        props = dbus.Interface(item, "org.freedesktop.DBus.Properties")
        attrs = dict(props.Get("org.freedesktop.Secret.Item", "Attributes"))
        label = props.Get("org.freedesktop.Secret.Item", "Label")
        if "antigravity" in str(attrs).lower() or "antigravity" in str(label).lower():
            print(" candidate:", path, label, attrs)
            found = item
if found is None:
    sys.exit("no antigravity item in keyring")
iface = dbus.Interface(found, "org.freedesktop.Secret.Item")
secret = iface.GetSecret(dbus.ObjectPath(session_path))
blob = bytes(bytearray(secret[2])).decode("utf-8", "replace")
os.makedirs(os.path.expanduser("~/.gemini/antigravity-cli"), exist_ok=True)
path = os.path.expanduser("~/.gemini/antigravity-cli/antigravity-oauth-token")
with open(path, "w") as f:
    f.write(blob)
os.chmod(path, 0o600)
d = json.loads(blob)
t = d.get("token", d)
print("wrote", path, "keys=", sorted(t.keys()), "expiry=", t.get("expiry"), "has_access=", bool(t.get("access_token")))
