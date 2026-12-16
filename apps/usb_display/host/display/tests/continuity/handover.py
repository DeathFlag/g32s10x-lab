"""Single-use watcher state. Adapters supply process, window and display primitives."""
if not __debug__:
    raise RuntimeError('checks required')

def receive(pipe):
    try:
        return pipe.recv()
    except (EOFError, OSError, ValueError):
        return ('disconnect',)

def monitor(channel, signals, accepted, recover):
    # Intent and process handles are already pinned before entry. Check both
    # sources on every turn. Never depend on an EOF arriving before wait().
    armed = False
    while True:
        dead = signals()
        if dead:
            return recover(dead, armed)
        try:
            if not channel.poll(.008):
                continue
        except (EOFError, OSError, ValueError):
            return recover('pipe', armed)
        event = receive(channel)
        if not event or event[0] == 'disconnect':
            return recover('EOF', armed)
        if event[0] == 'cancel':
            return recover('cancel', armed)
        if event[0] == 'stop':
            return recover('normal', armed)
        try:
            if event[0] == 'enabled' and not armed:
                accepted(event)
                armed = True
                channel.send('armed')
            elif event[0] == 'bind' and armed:
                accepted(event)
                channel.send('bound')
            elif event[0] == 'watch-first' and armed:
                return 'watch-first'
            else:
                break
        except (EOFError, OSError, ValueError, AssertionError):
            return recover('broken handover', armed)
    return recover('unexpected message', armed)

def disposition(intent, live, started, current, claim):
    if current != intent['nonce'] or claim or not started:
        return 'no authority'
    primary, target = live[:2]
    if primary != intent['primary']:
        raise RuntimeError('physical primary changed')
    if target == intent['idle']:
        return 'already idle'
    if target != intent['active']:
        raise RuntimeError('dedicated path changed')
    return 'withdraw'
