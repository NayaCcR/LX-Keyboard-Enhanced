"""Identity-checked telemetry, with no mode/configuration commands."""
class SyncUnavailable(Exception):pass
class AmbiguousTarget(SyncUnavailable):pass

def identity(payload):
    if len(payload)<2:raise SyncUnavailable('键盘确认不完整')
    error=int.from_bytes(payload[:2],'little')
    if error:raise SyncUnavailable('键盘通道未就绪，请检查连接或更新键盘固件')
    if len(payload)!=10 or payload[2]>3 or payload[3]!=0 or not any(payload[4:]):
        raise SyncUnavailable('键盘身份无效')
    return {'mode':payload[2],'mac':payload[4:],'serial':'LXKBDEV'+payload[4:].hex().upper()}

def stats_payload(values,peer):
    cpu,gpu,ram=values['cpu'],values['gpu'],values['ram']
    if any(type(v) is not int for v in (cpu,gpu,ram)):raise ValueError('Invalid load sample')
    if not (0<=cpu<=100 and 0<=ram<=100 and (0<=gpu<=100 or gpu==0xFF)):
        raise ValueError('Invalid load sample')
    return bytes([33,cpu,gpu,ram])+peer['mac']

def confirm(payload,peer):
    reply=identity(payload)
    if reply!=peer:raise SyncUnavailable('键盘身份或模式已变化，暂缓同步')
    return reply
