var m = null;
try {
    var mods = Process.enumerateModules();
    for (var i = 0; i < mods.length; i++) {
        if ((mods[i].name || '').toLowerCase().indexOf('permission') >= 0) { m = mods[i]; break; }
    }
} catch (e) { }
if (m) {
    var t = m.base.add(0x1821B4);
    Interceptor.attach(t, {
        onEnter: function (a) {
            var size = a[2].toInt32();
            var rec = { fired: 'inst', size: size, buf: a[1].toString() };
            try {
                var n = (size > 0 && size < 0x8000) ? size : 0x100;
                var arr = new Uint8Array(a[1].readByteArray(n));
                var s = '';
                for (var i = 0; i < arr.length; i++) s += ('0' + arr[i].toString(16)).slice(-2);
                rec.bytes = s;
            } catch (e) { rec.rerr = String(e); }
            try { send(rec); } catch (e) { }
            try {
                var f = new File('/data/local/tmp/hookbuf_' + Process.id + '.bin', 'wb');
                f.write(arr.buffer); f.flush(); f.close();
            } catch (e) { }
        }
    });
    send({ ready: true, base: m.base.toString(), pid: Process.id });
} else {
    send({ nomod: true, pid: Process.id });
}
