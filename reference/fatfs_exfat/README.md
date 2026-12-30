# Badge-5 零侵入 FatFs exFAT 组件（ESP-IDF 5.5）

将 `fatfs/` 目录复制到任意 ESP32-S3 工程的 `components/fatfs/`，并在 `sdkconfig.defaults` 开启：

```ini
CONFIG_FATFS_LFN_HEAP=y
CONFIG_FATFS_ALLOC_PREFER_EXTRAM=n
CONFIG_POCKET_TF_EXFAT=y
```

删除旧 `sdkconfig` 后重编即可在不修改本地 `$IDF_PATH` 的前提下原生挂载 **FAT32 + exFAT** 内存卡（64 GB / 128 GB / 256 GB 新卡免格式化直读 `/OS/` 与 `/GAMES/`）。
