var m = null;
try {
    var mods = Process.enumerateModules();
    for (var i = 0; i < mods.length; i++) {
        if ((mods[i].name || '').toLowerCase().indexOf('permission') >= 0) { m = mods[i]; break; }
    }
} catch (e) { }
if (!m) { send({ nomod: true, pid: Process.id }); } else {
    function hook(off, tag) {
        try {
            Interceptor.attach(m.base.add(off), {
                onEnter: function () {
                    var bt = [];
                    try {
                        var t = Thread.backtrace(this.context, Backtracer.ACCURATE);
                        for (var i = 0; i < t.length && i < 8; i++) bt.push(t[i].sub(m.base).toString());
                    } catch (e) { bt.push('bterr:' + e); }
                    send({ tag: tag, pid: Process.id, bt: bt, lr: this.returnAddress.sub(m.base).toString() });
                }
            });
            send({ installed: tag, pid: Process.id });
        } catch (e) { send({ installerr: tag, err: String(e) }); }
    }
    hook(0xc449c, 'asm_str');
    hook(0xbef24, 'jni_install_env');
    hook(0xc160c, 'jni_install_module');
}
