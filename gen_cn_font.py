from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

FONT_PATH = r"C:\Users\STG-DEV022\esp\fonts\NotoSansSC-Regular.otf"
OUT_PATH = Path(r"C:\Users\STG-DEV022\.gemini\antigravity\scratch\pocket-multiboot\main\font_cn16.h")

UI_TEXTS = [
    "魔盒启动器",
    "本机玩法",
    "占用",
    "剩余",
    "总计",
    "安装新玩法",
    "常用魔盒",
    "加入常用魔盒",
    "移出常用魔盒",
    "已加入常用魔盒",
    "已移出常用魔盒",
    "常用魔盒为空",
    "主页长按OK加入常用",
    "OK启动 长按收藏/删除",
    "OK启动 长按移出 A返回",
    "★",
    "安装历史",
    "本机信息",
    "启动当前系统",
    "退出启动器",
    "长按OK删除",
    "OK启动",
    "未检测到内存卡",
    "内存卡格式不支持",
    "请格式化为 FAT32 格式",
    "请插入 FAT32 格式内存卡",
    "将固件 .bin 放入 /OS/ 目录",
    "插卡后按 B 键刷新",
    "按 B 键重新检测",
    "当前系统：",
    "当前使用",
    "目录 /OS/ 下暂无 .bin 固件",
    "请复制或通过USB推送固件",
    "备份当前系统到内存卡",
    "启动当前系统（退出）",
    "等待电脑通过 USB 推送",
    "连接数据线后运行推送工具",
    "备份当前系统",
    "暂无历史记录",
    "切换或安装后自动记录",
    "电池电量",
    "充电中",
    "已充满",
    "电池供电",
    "未接电池",
    "内存信息",
    "本机内存",
    "闪存",
    "空闲内存",
    "存储空间",
    "刷新列表",
    "旋钮选择",
    "按压确认",
    "A返回",
    "A取消",
    "B刷新",
    "确认操作",
    "确认切换到此系统？",
    "确认退出启动器？",
    "将直接启动当前系统",
    "不会修改内部固件",
    "确认备份当前系统？",
    "将保存到 /OS/backup_ota0.bin",
    "大小：",
    "确认",
    "取消",
    "正在切换系统",
    "正在备份系统",
    "正在备份原系统设置...",
    "正在擦除系统分区...",
    "正在写入新系统...",
    "正在校验固件完整性...",
    "正在恢复系统设置...",
    "切换完成，正在重启...",
    "正在读取并备份...",
    "请勿断电或拔卡！",
    "写入失败",
    "备份成功",
    "备份失败",
    "已保存 backup_ota0.bin",
    "按任意键返回...",
    "按 确认 / A / B 继续",
    "分区缺失",
    "无法读取固件文件",
    "固件超过 4MB 上限",
    "文件头无效（非ESP固件）",
    "芯片不匹配（非ESP32-S3）",
    "请勿放合并包（非单应用固件）",
    "读取内存卡出错",
    "写入 Flash 失败",
    "固件校验未通过",
    "设置启动分区失败",
    "内存不足",
    "当前分区无有效系统",
    "无法创建备份文件",
    "写入内存卡失败",
    "正在通过 USB 接收固件...",
    "正在格式化内存卡为 FAT32...",
    "正在识别内存卡容量...",
    "正在格式化小容量内存卡...",
    "正在挂载并初始化目录...",
    "正在准备格式化 FAT32...",
    "请检查内存卡后按B键重试",
    "自动格式化新卡",
    "格式化成功",
    "格式化失败",
    "请检查内存卡后重试",
    "已自动转换为 FAT32",
    "已自动备份当前系统到新卡",
    "检测到新卡，正在准备...",
    "USB 传输完成",
    "USB 传输",
    "操作菜单",
    "切换并启动此系统",
    "删除此系统镜像",
    "返回列表",
    "确认删除此系统？",
    "将从内存卡永久删除",
    "删除成功",
    "删除失败",
    "已从内存卡删除",
    "无法删除文件",
    "文件不存在或已删除",
    "启动",
    "推送",
    "AI护照多宝箱",
    "直播电视",
    "工作工具箱",
    "对讲机",
    "小智AI对话机器人",
    "靠送外卖养娇妻",
    "陀螺坦克",
    "山海噬灵",
    "极限滑雪大冒险",
    "318模拟器",
    "口袋百宝袋",
    "随身BB机",
    "（）：？！，。、—",
]

chars = sorted({ch for s in UI_TEXTS for ch in s if ord(ch) >= 0x80})
print(f"Unique CJK/symbol chars: {len(chars)}")

font = ImageFont.truetype(FONT_PATH, 14)

lines = [
    "#pragma once",
    "#include <stdint.h>",
    "#include <stddef.h>",
    "",
    "typedef struct {",
    "    uint16_t code;",
    "    uint8_t bitmap[32]; // 16x16, 2 bytes/row, MSB left",
    "} cn_glyph16_t;",
    "",
    f"static const cn_glyph16_t FONT_CN16[{len(chars)}] = {{",
]

for ch in chars:
    img = Image.new("L", (16, 16), 0)
    draw = ImageDraw.Draw(img)
    bbox = draw.textbbox((0, 0), ch, font=font)
    w = bbox[2] - bbox[0]
    h = bbox[3] - bbox[1]
    x = (16 - w) // 2 - bbox[0]
    y = (16 - h) // 2 - bbox[1]
    draw.text((x, y), ch, fill=255, font=font)

    rows = []
    for py in range(16):
        b0 = 0
        b1 = 0
        for px in range(8):
            if img.getpixel((px, py)) >= 110:
                b0 |= (0x80 >> px)
        for px in range(8):
            if img.getpixel((px + 8, py)) >= 110:
                b1 |= (0x80 >> px)
        rows.append(f"0x{b0:02X},0x{b1:02X}")
    lines.append(f"    {{ 0x{ord(ch):04X}, {{ {','.join(rows)} }} }}, // {ch}")

lines.append("};")
lines.append(f"static const size_t FONT_CN16_COUNT = {len(chars)};")

OUT_PATH.write_text("\n".join(lines) + "\n", encoding="utf-8")
print(f"Wrote {OUT_PATH} ({OUT_PATH.stat().st_size} bytes)")
