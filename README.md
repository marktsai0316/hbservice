# hbservice

用 C 寫的 Windows Service：每秒產生一次 heartbeat，記錄 CPU、iGPU、dGPU、NPU 使用率，
並在本機登入者的桌面發出 beep 聲。
在 Linux 上編譯，在 64 位元 Windows 10 / Server 2016 以上執行。

## 編譯（Ubuntu / Debian）

```bash
sudo apt install make gcc-mingw-w64-x86-64
make
```

產出 `build/hbservice.exe` 和 `build/hbservice.ini`，不需要其他 DLL。

## 安裝

把兩個檔案放到 `C:\Program Files\hbservice\`，然後執行：

```powershell
.\hbservice.exe install
.\hbservice.exe start
```

| 指令 | 功能 | 需要管理員 |
|---|---|---|
| `install` | 安裝服務，開機自動啟動，異常結束後自動重啟 | 是 |
| `uninstall` | 停止並移除服務 | 是 |
| `start` / `stop` / `restart` | 控制服務，等狀態確實改變才結束 | 是 |
| `status` | 顯示狀態、PID、beep 開關、最後一次 heartbeat | 否 |
| `usage` | 顯示目前的 CPU、iGPU、dGPU、NPU 使用率 | 否 |
| `beep [on\|off]` | 開啟或關閉 beep，立即生效；省略則顯示目前設定 | 設定檔不可寫入時才需要 |
| `console [秒數]` | 不安裝，直接執行 | 否 |

需要管理員的指令會自動顯示 UAC 視窗。腳本中請加 `--no-elevate`，權限不足時直接傳回代碼 5。

結束代碼：0 成功、1 失敗、2 用法錯誤、3 服務未執行、5 權限不足。

## 運作方式

- 服務在 Session 0 以 LocalSystem 執行，那裡的 `Beep()` 使用者聽不到。
  所以服務會用登入者的權限，在其 session 啟動同一個程式的 `beeper` 模式。
- 服務每次 heartbeat 會觸發一個 event，`beeper` 收到才發聲。服務停止或卡住，聲音就會停。
- 聲音用 waveOut 播放，兩聲之間持續播放靜音，間隔才會準確。Windows 的 `Beep()` 實測會
  延遲約 0.6 秒，且聲音不完整。持續播放可能會讓電腦不會自動進入睡眠。
- 沒有人在本機登入時沒有聲音，heartbeat 照常執行。不支援遠端桌面的 session。

## 使用率

- 來源是 Windows 效能計數器，算法比照工作管理員：GPU / NPU 取最忙的引擎。
- iGPU、dGPU、NPU 由 DXGI 與 DXCore 的硬體屬性區分。GPU / NPU 需要 Windows 10 2004 以上，
  NPU 還需要驅動程式與 Windows 版本提供計數器。較舊的系統只有 CPU。
- 每秒在獨立執行緒取樣，寫入 `heartbeat.txt`：

```
cpu_percent=12.3
cpu_name=Intel(R) Core(TM) i7-9700K CPU @ 3.60GHz
igpu0_percent=4.5
igpu0_name=Intel(R) UHD Graphics 630
```

同類裝置有多個時依序編號（`dgpu0`、`dgpu1`）。值留空代表沒有資料；沒有該裝置就沒有該行。

## 檔案

- `%ProgramData%\hbservice\heartbeat.txt`：最後一次 heartbeat 的 Unix 時間、次數、PID 與使用率
- `%ProgramData%\hbservice\hbservice.log`：啟動、停止與錯誤，超過 1 MB 會輪替
- `hbservice.ini`：間隔、頻率、長度、是否取得使用率。修改後要重新啟動服務；只有
  `[beep]` 的 `enabled` 會立即生效，也可以用 `beep on` / `beep off` 切換
