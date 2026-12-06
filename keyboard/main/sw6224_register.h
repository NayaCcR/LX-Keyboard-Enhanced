#ifndef __SW6224_REGISTER_H__
#define __SW6224_REGISTER_H__

#define SW6224_REG_KEY_CONFIG          0x03         // 按键配置寄存器
#define SW6224_REG_SHORT_KEY_EVENT     0x04         // 短按键事件寄存器
#define SW6224_REG_LED_STATUS          0x06         // 灯显状态寄存器
#define SW6224_REG_KEY_EVENT_IND       0x07         // 按键事件指示寄存器
#define SW6224_REG_PORT_REMOVAL_EVENT  0x08         // 端口拔出事件指示寄存器
#define SW6224_REG_PORT_INSERT_EVENT   0x09         // 端口插入事件指示寄存器
#define SW6224_REG_BAT_ALARM_EVENT     0x0A         // 电池异常事件指示寄存器
#define SW6224_REG_SYS_ALARM0          0x0B         // 系统异常事件指示寄存器0
#define SW6224_REG_SYS_STATUS          0x0C         // 系统状态指示寄存器
#define SW6224_REG_QC_PROTOCOL         0x0F         // 快充协议指示寄存器
#define SW6224_REG_ADC_CONFIG          0x12         // ADC配置寄存器
#define SW6224_REG_ADC_DATA_HIGH       0x13         // ADC数据高8位寄存器
#define SW6224_REG_ADC_DATA_LOW        0x14         // ADC数据低4位寄存器
#define SW6224_REG_IO_CTRL_EN          0x18         // 输入输出控制使能寄存器
#define SW6224_REG_PORT_EVENT_TRIG     0x19         // 端口事件触发寄存器
#define SW6224_REG_QC_CONFIG0          0x1A         // 快充配置寄存器0
#define SW6224_REG_QC_CONFIG1          0x1B         // 快充配置寄存器1
#define SW6224_REG_QC_CONFIG2          0x1C         // 快充配置寄存器2
#define SW6224_REG_QC_CONFIG3          0x1D         // 快充配置寄存器3
#define SW6224_REG_QC_CONFIG4          0x1E         // 快充配置寄存器4
#define SW6224_REG_QC_LED_STATUS       0x1F         // 快充指示灯状态寄存器
#define SW6224_REG_WLED_SETUP          0x20         // WLED设置寄存器
#define SW6224_REG_SYS_ALARM1          0x21         // 系统异常事件指示寄存器1
#define SW6224_REG_PD_CMD              0x22         // PD命令寄存器
#define SW6224_REG_TYPEC_CONFIG        0x28         // TypeC配置寄存器
#define SW6224_REG_TYPEC_STATUS        0x29         // TypeC指示寄存器
#define SW6224_REG_PD_CONFIG0          0x2A         // PD配置寄存器0
#define SW6224_REG_PD_CONFIG1          0x2B         // PD配置寄存器1
#define SW6224_REG_PD_CONFIG2          0x2C         // PD配置寄存器2
#define SW6224_REG_MULTI_PORT_PD_CTRL  0x2D         // 多口场景PD控制寄存器
#define SW6224_REG_SMALL_CURR_CTRL     0x2E         // 小电流充电控制寄存器
#define SW6224_REG_DETECT_CONFIG0      0x30         // 接入拔出检测配置寄存器0
#define SW6224_REG_DETECT_CONFIG1      0x31         // 接入拔出检测配置寄存器1
#define SW6224_REG_SMALL_CURR_CONFIG   0x33         // 小电流充电配置寄存器
#define SW6224_REG_BOOST_CONFIG0       0x40         // Boost配置寄存器0
#define SW6224_REG_BOOST_CONFIG1       0x41         // Boost配置寄存器1
#define SW6224_REG_CHARGER_CONFIG0     0x42         // Charger配置寄存器0
#define SW6224_REG_CHARGER_CONFIG1     0x43         // Charger配置寄存器1
#define SW6224_REG_CHARGER_CONFIG2     0x44         // Charger配置寄存器2
#define SW6224_REG_CHARGER_CONFIG3     0x45         // Charger配置寄存器3
#define SW6224_REG_CHARGER_CONFIG4     0x46         // Charger配置寄存器4
#define SW6224_REG_NTC_CONFIG0         0x47         // NTC配置寄存器0
#define SW6224_REG_NTC_CONFIG1         0x48         // NTC配置寄存器1
#define SW6224_REG_TEMP_SETTINGS       0x49         // 温度设置寄存器
#define SW6224_REG_CHIP_VERSION        0x57         // 芯片版本寄存器
#define SW6224_REG_FINAL_SOC           0x72         // 最终电量寄存器
#define SW6224_REG_BAT_CAP_LOW         0x73         // 电池容量低8位寄存器
#define SW6224_REG_BAT_CAP_HIGH        0x74         // 电池容量高4位寄存器
#define SW6224_REG_CHARGE_CONTROL      0x7A         // 充电控制寄存器
#define SW6224_REG_PROCESSED_SOC       0x7E         // 最终处理电量寄存器

#endif
