import frida, sys, time, os
os.chdir(os.path.dirname(os.path.abspath(__file__)))
SCRIPT = open('hook_bt.js').read()
ADDR = '127.0.0.1:27100'
OUT = 'hookbuf.log'
dur = float(sys.argv[1]) if len(sys.argv) > 1 else 180.0

open(OUT, 'w').write('')
log = open(OUT, 'a')

def w(s):
    log.write(s + '\n'); log.flush()

def mk(tag):
    def on_message(msg, data):
        if msg.get('type') == 'send':
            p = msg['payload']
            if p.get('fired'):
                w('FIRED[%s] size=%s buf=%s' % (tag, p.get('size'), p.get('buf')))
                if p.get('bytes'): w('BYTES[%s] %s' % (tag, p['bytes']))
            else:
                w('MSG[%s] %s' % (tag, str(p)))
    return on_message

dev = frida.get_device_manager().add_remote_device(ADDR)
attached = {}

# 先挂主进程
try:
    for p in dev.enumerate_processes():
        if 'SKRoot' in (p.name or '') or 'permission' in (p.name or '').lower():
            s = dev.attach(p.pid); sc = s.create_script(SCRIPT); sc.on('message', mk('main/%d' % p.pid)); sc.load()
            attached[p.pid] = True; w('ATTACH main %d' % p.pid)
except Exception as e:
    w('MAINERR %s' % e)

t0 = time.time()
while time.time() - t0 < dur:
    try:
        for p in dev.enumerate_processes():
            if p.pid in attached: continue
            nm = (p.name or '')
            if ('SKRoot' not in nm) and ('permission' not in nm.lower()) and ('F0F0' not in nm):
                continue
            attached[p.pid] = True
            w('SEEN %d %s' % (p.pid, nm))
            try:
                s = dev.attach(p.pid)
                sc = s.create_script(SCRIPT); sc.on('message', mk('c/%d' % p.pid)); sc.load()
                w('ATTACH %d' % p.pid)
            except Exception as e:
                w('ATTACHERR %d %s' % (p.pid, e))
    except Exception as e:
        w('ENUMERR %s' % e)
    time.sleep(0.02)

