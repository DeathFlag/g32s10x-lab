# Graphics Middleware 2.0 快速上手

在 Lab 根目錄使用 C11 編譯器、CMake 3.16 以上、Bash 和 nm。主機範例使用記憶體模擬顯示器，不需要 SDK、板卡或素材。

```sh
bash examples/test.sh
# 只建置並執行一個範例
build=$(mktemp -d)
cmake -S examples -B "$build"
cmake --build "$build" --target minimal_app
"$build/minimal_app/minimal_app"
```

五項測試應全部成功，最後顯示 `pixels_only linkage PASS`。第五項 `gfx_ops_v2` 檢查兩條路徑的輸出、越界保護與失效票據。

| 要做的事 | 從這裡開始 | 必須保持的契約 |
| --- | --- | --- |
| 新建應用 | [minimal_app](minimal_app/main.c) | 複製目錄，修改 `add_executable` 的目標名和 `host_router` 參數，在上層 CMake 的迴圈加入新名稱。零初始化 context，提交 `GFX_AUTO` 作業，持有所有平面直到相同票據完成。 |
| 新增板卡 | [minimal_board_port](minimal_board_port/main.c) | 用 `gfx_swapchain_core_link` 連結核心，實作幾何、快取、切頁、掃描證據、計時和鎖。範例配置 8×4 雙頁。實機要有互斥與掃描完成證據。取得的頁只能提交或丟棄一次。 |
| 加入加速器 | [minimal_accel_backend](minimal_accel_backend/device.c) | 與第一例編譯同一份應用。透過 `gfx_extension_t` 宣告能力，實作提交、查詢和取消。檢查實際後端為 `GFX_ACCEL_2D`。示範使用同步算術模擬單一在途工作，硬體取消需先確定寫入停止。 |
| 只用像素操作 | [pixels_only](pixels_only/main.c) | 只呼叫 `graphics565_pixels_link`。複製三個 RGB565 像素並檢查尾端哨兵，測試腳本再以 nm 查驗依賴。 |

平面容量與行距以位元組表示。範例中混合權重是 0 至 32。換成非連續平面、其他格式或非同步裝置前，先核對該算子的能力和對齊限制。主機計時替身僅供範例使用。

## 放上目標板

在 `apps/` 增加目標及其 defconfig，對照 [目標表](../targets/g32s107_evb.json) 註冊核別、裝置與配套 worker。由板級適配器連接驅動。業務程式只使用圖形介面。依 [SDK 說明](../sdk/README.md) 配置外部來源、授權資源與獨立輸出目錄。完整樹可執行以下命令。

```sh
python3 tools/lab.py list
python3 tools/check_gfx.py
python3 tools/lab.py test --host
python3 tools/lab.py build graphics_showcase --sdk-lock strict
```

核對產物 manifest 的應用、共用庫、工具鏈、SPL、worker 與映像摘要。跨庫變更後要重新建置。範例和以上命令都不會燒錄裝置。
