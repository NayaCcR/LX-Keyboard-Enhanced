"""Idle timeouts and low-battery light cutoff (product USB only)."""
import queue
import struct
import tkinter as tk
from device import Device, device_present
from lx_protocol import POWER, POWER_REPLY

LIGHTS_MAX = 12 * 3600
SHUTDOWN_MAX = 24 * 3600
PERCENTS = [f'{value}%' for value in range(0, 101, 5)]


def validate(value):
    if len(value) != 3 or any(type(v) is not int for v in value):
        raise ValueError('无效的电源设置。')
    lights, shutdown, percent = value
    if lights and not 1 <= lights <= LIGHTS_MAX:
        raise ValueError('灯光时间需在 1 秒到 12 小时之间。')
    if shutdown and not 1 <= shutdown <= SHUTDOWN_MAX:
        raise ValueError('关机时间需在 1 秒到 24 小时之间。')
    if lights and shutdown and shutdown < lights:
        raise ValueError('关机时间不能早于灯光时间。')
    if not 0 <= percent <= 100:
        raise ValueError('低电量阈值超出范围。')
    return (lights, shutdown, percent)


def request(device, value=None):
    if device.role != 'keyboard':
        raise ValueError('电源设置只能写入键盘。')
    op = 0 if value is None else 1
    data = bytes((1, op)) + (b'' if value is None else struct.pack('<IIB', *validate(value)))
    try:
        payload = device.exchange(POWER, data, POWER_REPLY).payload
    except TimeoutError as error:
        message = '键盘未响应，请确认已升级支持电源设置的固件。' if op == 0 else '保存结果未确认，请重新读取键盘设置。'
        raise RuntimeError(message) from error
    if len(payload) != 13 or payload[:2] != bytes((1, op)):
        raise ValueError('电源设置响应格式不正确。')
    result = int.from_bytes(payload[2:4], 'little')
    if result:
        raise RuntimeError(f'键盘未接受设置（0x{result:04x}），请检查时间范围后重试。')
    return validate(struct.unpack('<IIB', payload[4:13]))


def transfer(candidate, value=None, *, factory=Device, present=device_present):
    if not candidate or candidate.get('role') != 'keyboard':
        raise ValueError('请连接键盘产品 USB。')
    desired = None if value is None else validate(value)
    if not present(candidate):
        raise RuntimeError('目标键盘已断开，请重新读取。')
    device = factory(candidate['port'])
    try:
        current = request(device)
        if desired is not None:
            if not present(candidate):
                raise RuntimeError('目标键盘已改变，请重新读取。')
            if current != desired and request(device, desired) != desired:
                raise RuntimeError('保存结果不一致，请重新读取。')
            current = request(device)
            if current != desired:
                raise RuntimeError('保存结果未校验通过，请重新读取。')
        return current
    finally:
        device.close()


def split(total):
    total = int(total)
    return total // 3600, total % 3600 // 60, total % 60


def join(hours, minutes, seconds):
    return int(hours) * 3600 + int(minutes) * 60 + int(seconds)


class PowerPage:
    def __init__(self, app, page):
        from appearance import frame, label, section_header
        from dropdown import Dropdown
        from ui_widgets import Button, Surface
        self.app = app
        self.busy = False
        self.loaded = None
        self.saved = None
        self.events = queue.Queue()
        px = lambda n: round(n * app.scale)
        card = Surface(page, radius=16, padding=(26, 14))
        card.pack(fill='x')
        section_header(card.body, '空闲与电源', 'battery')
        label(card.body, '键盘在设定时间内没有按键、鼠标或语音操作时，先关闭装饰灯，再自动关机。\n'
                         '时间为 0、电量为 0% 时表示从不执行；关机不能早于熄灯。',
              muted=True, wrap=px(580)).pack(anchor='w', pady=(px(12), px(20)))
        fields = frame(card.body)
        fields.pack(fill='x')

        def combo(parent, variable, values, chars):
            """Wrap the combobox in the same rounded surface the other pages use."""
            shell = Surface(parent, radius=9, padding=(7, 2))
            shell.pack(side='left')
            widget = Dropdown(shell.body, textvariable=variable, values=values,
                              state='disabled', style='Load.TCombobox', width=chars)
            widget.field_surface = shell
            widget.pack(fill='x', expand=True)
            return widget

        self.hours = []
        self.minutes = []
        self.seconds = []
        self.boxes = []
        for title, max_hours in (('灯光时间', 12), ('关机时间', 24)):
            row = frame(fields)
            row.pack(fill='x', pady=(0, px(14)))
            label(row, title + '：', size=12, bold=True).pack(side='left', padx=(0, px(16)))
            hour = tk.StringVar(value='0')
            minute = tk.StringVar(value='00')
            second = tk.StringVar(value='00')
            hour_box = combo(row, hour, [str(i) for i in range(max_hours + 1)], 6)
            label(row, '时', size=11, muted=True).pack(side='left', padx=(px(6), px(10)))
            label(row, ':', size=12, bold=True).pack(side='left', padx=(0, px(10)))
            minute_box = combo(row, minute, [f'{i:02d}' for i in range(60)], 6)
            label(row, '分', size=11, muted=True).pack(side='left', padx=(px(6), px(10)))
            label(row, ':', size=12, bold=True).pack(side='left', padx=(0, px(10)))
            second_box = combo(row, second, [f'{i:02d}' for i in range(60)], 6)
            label(row, '秒', size=11, muted=True).pack(side='left', padx=(px(6), 0))
            for variable in (hour, minute, second):
                variable.trace_add('write', lambda *_: self.update_buttons())
            self.hours.append(hour)
            self.minutes.append(minute)
            self.seconds.append(second)
            self.boxes += [hour_box, minute_box, second_box]
        row = frame(fields)
        row.pack(fill='x', pady=(0, px(14)))
        label(row, '低电量自动关闭灯光：', size=12, bold=True).pack(side='left', padx=(0, px(16)))
        self.percent = tk.StringVar(value='0%')
        self.percent_box = combo(row, self.percent, PERCENTS, 7)
        self.percent.trace_add('write', lambda *_: self.update_buttons())
        self.boxes.append(self.percent_box)
        label(card.body, '低电量阈值按电量计读数判断，与“灯光”页的低电压保护相互独立。',
              muted=True, size=10).pack(anchor='w', pady=(0, px(14)))
        buttons = frame(card.body)
        buttons.pack(fill='x')
        self.read_button = Button(buttons, text='读取键盘', height=32, command=self.read)
        self.read_button.pack(side='left')
        self.save_button = Button(buttons, text='保存到键盘', kind='primary', height=32, command=self.save)
        self.save_button.pack(side='left', padx=px(10))
        self.status = tk.StringVar()
        self.status_label = label(card.body, variable=self.status, muted=True, size=11, wrap=px(640))

        def show_status(*_):
            if self.status.get():
                self.status_label.pack(anchor='w', pady=(px(12), 0))
            else:
                self.status_label.pack_forget()

        self.status.trace_add('write', show_status)
        self.update_buttons()
        app.root.after(150, self.poll)

    def candidate(self):
        found = [d for d in self.app.available if d['role'] == 'keyboard']
        return found[0] if len(found) == 1 else None

    def selection(self):
        times = tuple(join(h.get(), m.get(), s.get())
                      for h, m, s in zip(self.hours, self.minutes, self.seconds))
        return times + (int(self.percent.get().rstrip('%')),)

    def editable(self):
        return not self.busy and not self.app.working

    def update_buttons(self):
        if not hasattr(self, 'save_button'):
            return
        free = self.editable()
        loaded = self.loaded is not None and self.loaded == self.candidate()
        self.read_button['state'] = 'normal' if free else 'disabled'
        self.save_button['state'] = 'normal' if free and loaded and self.selection() != self.saved else 'disabled'
        for box in self.boxes:
            box.configure(state='readonly' if free and loaded else 'disabled')

    def read(self):
        self.run()

    def save(self):
        if not self.editable() or self.loaded != self.candidate():
            return
        chosen = self.selection()
        if chosen != self.saved:
            self.run(chosen)

    def run(self, value=None):
        if self.busy or self.app.working:
            return
        candidate = self.app.require_keyboard_usb()
        if not candidate:
            return
        if value is not None and candidate != self.loaded:
            self.status.set('请先读取键盘，再保存设置。')
            return
        self.busy = True
        self.update_buttons()
        self.status.set('正在读取…' if value is None else '正在保存并校验…')

        def work():
            try:
                self.events.put({'value': transfer(candidate, value), 'device': candidate, 'write': value is not None})
            except Exception as error:
                self.events.put({'error': str(error)})
            finally:
                self.events.put({'done': True})

        self.app.begin_job(work)

    def poll(self):
        while not self.events.empty():
            event = self.events.get_nowait()
            if 'value' in event:
                self.loaded = event['device']
                self.saved = event['value']
                lights, shutdown, percent = event['value']
                for variables, total in zip(zip(self.hours, self.minutes, self.seconds), (lights, shutdown)):
                    hours, minutes, seconds = split(total)
                    variables[0].set(str(hours))
                    variables[1].set(f'{minutes:02d}')
                    variables[2].set(f'{seconds:02d}')
                self.percent.set(f'{percent}%')
                self.status.set('已保存到键盘，重新开机后仍有效。' if event['write'] else '已读取键盘设置。')
            if 'error' in event:
                self.status.set(event['error'])
            if event.get('done'):
                self.busy = False
        if not self.busy and self.loaded is not None and self.loaded != self.candidate():
            self.loaded = None
            self.saved = None
            self.status.set('')
        self.update_buttons()
        if not self.app.closing:
            self.app.root.after(150, self.poll)
