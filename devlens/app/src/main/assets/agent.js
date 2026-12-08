"use strict";
var $_ = undefined;

// Use Frida's native send() for all output to host
function emit(obj) {
    send(obj);
}

// Route console.log/warn/error through Frida's send()
console.log = function() {
    var args = Array.prototype.slice.call(arguments);
    var msg = args.map(function(a) {
        if (typeof a === "object") try { return JSON.stringify(a, null, 2); } catch(e) { return String(a); }
        return String(a);
    }).join(" ");
    emit({ type: "log", level: "info", payload: msg });
};
console.warn = function() {
    var args = Array.prototype.slice.call(arguments);
    emit({ type: "log", level: "warn", payload: args.join(" ") });
};
console.error = function() {
    var args = Array.prototype.slice.call(arguments);
    emit({ type: "log", level: "error", payload: args.join(" ") });
};

// Built-in functions
function help() {
    return [
        "DevLens Frida Console",
        "Built-in functions:",
        "  help()          - Show this help",
        "  info()          - Device & runtime info",
        "  app()           - Application info",
        "  activity()      - Current Activity",
        "  view(id)        - Find view by resource id (partial match)",
        "  classes(q)      - Search loaded classes (regex)",
        "  methods(cls)    - List methods of a class",
        "  fields(cls)     - List fields of a class",
        "  hook(cls,meth)  - Hook a Java method (logs args & return)",
        "  hookNative(addr)- Hook native function at address",
        "  unhookAll()     - Remove all hooks",
        "  modules()       - List loaded native modules",
        "  prefs()         - Dump SharedPreferences",
        "  toast(msg)      - Show Android toast",
        "  webDebug()      - Enable WebView debugging",
        "  webEval(js)     - Evaluate JS in WebView",
        "  $_              - Last result"
    ].join("\n");
}

function info() {
    return {
        id: Frida.id,
        version: Frida.version,
        heapSize: Frida.heapSize,
        runtime: Script.runtime,
        arch: Process.arch,
        platform: Process.platform,
        pageSize: Process.pageSize,
        pointerSize: Process.pointerSize,
        pid: Process.id
    };
}

function app() {
    if (!Java.available) return "Java not available";
    var result = {};
    Java.perform(function() {
        var ActivityThread = Java.use("android.app.ActivityThread");
        var at = ActivityThread.currentActivityThread();
        var appCtx = at.getApplication();
        var pm = appCtx.getPackageManager();
        var pkg = appCtx.getPackageName();
        var pi = pm.getPackageInfo(pkg, 0);
        result.package = pkg;
        result.versionName = pi.versionName.value;
        result.versionCode = pi.getLongVersionCode();
        result.targetSdk = appCtx.getApplicationInfo().targetSdkVersion.value;
        result.dataDir = appCtx.getApplicationInfo().dataDir.value;
        result.processName = Java.use("android.app.ActivityThread").currentProcessName();
    });
    return result;
}

function activity() {
    if (!Java.available) return "Java not available";
    var result = [];
    Java.perform(function() {
        var ActivityThread = Java.use("android.app.ActivityThread");
        var at = ActivityThread.currentActivityThread();
        var activities = at.mActivities.value;
        var it = activities.values().iterator();
        while (it.hasNext()) {
            var record = it.next();
            var act = record.activity.value;
            if (act !== null) {
                result.push({
                    class: act.getClass().getName(),
                    title: act.getTitle() ? act.getTitle().toString() : "",
                    resumed: record.paused.value === false
                });
            }
        }
    });
    return result;
}

function view(idStr) {
    if (!Java.available) return "Java not available";
    var result = [];
    Java.perform(function() {
        var ActivityThread = Java.use("android.app.ActivityThread");
        var at = ActivityThread.currentActivityThread();
        var activities = at.mActivities.value;
        var it = activities.values().iterator();
        while (it.hasNext()) {
            var record = it.next();
            var act = record.activity.value;
            if (act === null) continue;
            var decor = act.getWindow().getDecorView();
            _findViewsById(decor, idStr, result);
        }
    });
    return result.length === 1 ? result[0] : result;
}

function _findViewsById(v, idStr, out) {
    Java.perform(function() {
        try {
            var id = v.getId();
            if (id !== -1) {
                try {
                    var name = v.getResources().getResourceEntryName(id);
                    if (name && name.indexOf(idStr) >= 0) {
                        out.push({
                            id: name,
                            class: v.getClass().getName(),
                            text: v.getText ? String(v.getText()) : "",
                            visibility: v.getVisibility(),
                            width: v.getWidth(),
                            height: v.getHeight()
                        });
                    }
                } catch(e) {}
            }
        } catch(e) {}
        var ViewGroup = Java.use("android.view.ViewGroup");
        if (ViewGroup.class.isInstance(v)) {
            var vg = Java.cast(v, ViewGroup);
            for (var i = 0; i < vg.getChildCount(); i++) {
                _findViewsById(vg.getChildAt(i), idStr, out);
            }
        }
    });
}

function classes(query) {
    if (!Java.available) return "Java not available";
    var regex = new RegExp(query || ".", "i");
    var matched = [];
    Java.enumerateLoadedClasses({
        onMatch: function(name) {
            if (regex.test(name)) matched.push(name);
        },
        onComplete: function() {}
    });
    matched.sort();
    return matched.length > 200 ? matched.slice(0, 200).concat(["... (" + matched.length + " total)"]) : matched;
}

function methods(className) {
    if (!Java.available) return "Java not available";
    var result = [];
    Java.perform(function() {
        var cls = Java.use(className);
        var ms = cls.class.getDeclaredMethods();
        for (var i = 0; i < ms.length; i++) {
            result.push(ms[i].toString());
        }
    });
    return result;
}

function fields(className) {
    if (!Java.available) return "Java not available";
    var result = [];
    Java.perform(function() {
        var cls = Java.use(className);
        var fs = cls.class.getDeclaredFields();
        for (var i = 0; i < fs.length; i++) {
            var f = fs[i];
            result.push(f.toString());
        }
    });
    return result;
}

var _hooks = [];
function hook(className, methodName) {
    if (!Java.available) return "Java not available";
    Java.perform(function() {
        var cls = Java.use(className);
        var overloads = cls[methodName].overloads;
        overloads.forEach(function(ol) {
            ol.implementation = function() {
                var args = Array.prototype.slice.call(arguments);
                emit({ type: "log", level: "info", payload: "→ " + className + "." + methodName + "(" + args.map(String).join(", ") + ")" });
                var ret = ol.apply(this, arguments);
                emit({ type: "log", level: "info", payload: "← " + className + "." + methodName + " => " + String(ret) });
                return ret;
            };
            _hooks.push({ cls: cls, method: methodName, overload: ol });
        });
    });
    return "Hooked " + className + "." + methodName + " (" + _hooks.length + " hooks total)";
}

function hookNative(addrOrName) {
    var addr;
    if (typeof addrOrName === "string") {
        var exp = Module.findExportByName(null, addrOrName);
        if (!exp) return "Export not found: " + addrOrName;
        addr = exp;
    } else {
        addr = ptr(addrOrName);
    }
    Interceptor.attach(addr, {
        onEnter: function(args) {
            emit({ type: "log", level: "info", payload: "→ native " + addr + " args[0]=" + args[0] + " args[1]=" + args[1] });
        },
        onLeave: function(retval) {
            emit({ type: "log", level: "info", payload: "← native " + addr + " ret=" + retval });
        }
    });
    return "Hooked native " + addr;
}

function unhookAll() {
    _hooks.forEach(function(h) {
        try {
            h.cls[h.method].overloads.forEach(function(ol) {
                ol.implementation = null;
            });
        } catch(e) {}
    });
    _hooks = [];
    Interceptor.detachAll();
    return "All hooks removed";
}

function modules() {
    return Process.enumerateModules().map(function(m) {
        return { name: m.name, base: m.base, size: m.size, path: m.path };
    });
}

function prefs() {
    if (!Java.available) return "Java not available";
    var result = {};
    Java.perform(function() {
        var ctx = Java.use("android.app.ActivityThread").currentApplication();
        var prefsDir = new Java.use("java.io.File")(ctx.getApplicationInfo().dataDir.value + "/shared_prefs");
        if (!prefsDir.exists()) { result._error = "No shared_prefs dir"; return; }
        var files = prefsDir.listFiles();
        if (!files) return;
        for (var i = 0; i < files.length; i++) {
            var fname = files[i].getName();
            var prefName = fname.replace(".xml", "");
            try {
                var sp = ctx.getSharedPreferences(prefName, 0);
                var all = sp.getAll();
                var map = {};
                var keys = all.keySet().iterator();
                while (keys.hasNext()) {
                    var key = keys.next();
                    map[key] = String(all.get(key));
                }
                result[prefName] = map;
            } catch(e) {
                result[prefName] = "Error: " + e;
            }
        }
    });
    return result;
}

function toast(msg) {
    if (!Java.available) return "Java not available";
    Java.scheduleOnMainThread(function() {
        Java.perform(function() {
            var ctx = Java.use("android.app.ActivityThread").currentApplication();
            Java.use("android.widget.Toast").makeText(ctx, Java.use("java.lang.String").$new(msg), 1).show();
        });
    });
    return "Toast shown";
}

function webDebug() {
    if (!Java.available) return "Java not available";
    Java.perform(function() {
        Java.use("android.webkit.WebView").setWebContentsDebuggingEnabled(true);
    });
    return "WebView debugging enabled (open chrome://inspect)";
}

function webEval(js) {
    if (!Java.available) return "Java not available";
    var found = false;
    Java.perform(function() {
        Java.choose("android.webkit.WebView", {
            onMatch: function(wv) {
                if (!found) {
                    Java.scheduleOnMainThread(function() {
                        wv.evaluateJavascript(js, null);
                    });
                    found = true;
                }
            },
            onComplete: function() {}
        });
    });
    return found ? "Evaluated in WebView" : "No WebView found";
}

// Eval handler
function handleEval(id, code) {
    try {
        var result = (0, eval)(code);
        $_ = result;
        var val;
        if (result === undefined) val = "undefined";
        else if (result === null) val = "null";
        else if (typeof result === "object") {
            try { val = JSON.stringify(result, null, 2); } catch(e) { val = String(result); }
        }
        else val = String(result);
        emit({ type: "res", id: id, value: val });
    } catch(e) {
        emit({ type: "log", level: "error", payload: String(e) });
    }
}

// Signal ready
emit({ type: "ready", pid: Process.id });

// Receive eval requests from host via Frida's recv() API
function waitForMessage() {
    recv("input", function(message) {
        try {
            var payload = message.payload;
            if (typeof payload === "string") {
                payload = JSON.parse(payload);
            }
            handleEval(payload.id, payload.code);
        } catch(e) {
            emit({ type: "log", level: "error", payload: "Parse error: " + e });
        }
        waitForMessage();
    });
}

waitForMessage();
