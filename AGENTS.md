# AI 開發說明（AGENTS.md）

給 AI 程式開發工具的專案說明。使用方式、指令和設定請看 [README.md](README.md)，這裡只寫修改程式時需要知道的事。

hbservice 是用 C（gnu11）寫的 Windows Service，用 MinGW-w64 編譯成單一 exe，沒有第三方執行期相依。

## 編譯

```bash
make                                 # Linux，需要 gcc-mingw-w64-x86-64
gmake CROSS=                         # Windows，在 Git Bash 執行
gmake CROSS= BUILD=build/test        # 編譯到其他資料夾，開發時請用這個
```

- 服務或 MCP 連線執行中會鎖住 `build/hbservice.exe`，連結會失敗。請編譯到 `build/test`，
  不要為了編譯而自行停止服務或結束程式。
- 使用 `-Wall -Wextra`，修改後不能有警告。
- 新增 `src/*.c` 會自動加入編譯；用到新的 Windows 函式庫時，要加到 `Makefile` 的 `LDLIBS`。

## 驗證

沒有自動化測試。修改後至少執行這些，都不需要管理員權限：

```bash
build/test/hbservice.exe version
build/test/hbservice.exe usage
build/test/hbservice.exe console 3   # 會發出 beep 聲
```

- `osd-unlock` 可以預覽解除鎖定的提示。其他畫面、聲音和服務行為要實際執行才能確認；沒有測到的要明確說明。
- 測試 `beep` / `osd` 開關請用 `build/test` 的副本。它們會改寫 exe 旁邊的 `hbservice.ini`，
  直接用 `build/hbservice.exe` 會改到使用者的設定。
- MCP 的測試方式見 [docs/mcp-test.md](docs/mcp-test.md)。

以下動作要先得到使用者同意：

- `install`、`uninstall`、`start`、`stop`、`restart`。這些會顯示 UAC 視窗並影響使用者的電腦；被取消時不要自動重試。
- commit、push、建立 tag 或 Release。

## 程式結構

| 檔案 | 內容 |
|---|---|
| `src/main.c` | 指令解析、自動提權 |
| `src/scm.c` | 安裝、啟動等 SCM 操作，`status`、`heartbeat` |
| `src/service.c` | 服務主迴圈、控制事件、`console` 模式 |
| `src/session.c` | 在登入者的 session 啟動程式；`Helper` 管理常駐程式 |
| `src/beeper.c`、`src/tone.c` | 發聲程式、waveOut 播放 |
| `src/osd_usage.c`、`src/osd_unlock.c` | 使用率 OSD、解除鎖定提示 |
| `src/usage.c` | CPU、記憶體、GPU、NPU 取樣 |
| `src/power.c` | 睡眠與喚醒，判斷 S3 / S4 |
| `src/mcp.c`、`src/json.c` | MCP server（stdio）、JSON 讀取 |
| `src/util.c` | 輸出、log、設定檔、`heartbeat.txt` |
| `tools/sbom.sh` | 產生 CycloneDX SBOM |

服務在 Session 0 以 LocalSystem 執行，不能直接發聲或顯示畫面。它用登入者的權限啟動同一個 exe 的內部模式：

```
service（Session 0）
├─ beeper      常駐，每次 heartbeat 由具名 event 通知
├─ osd-usage   常駐，收到 event 後讀取 heartbeat.txt 並重畫
└─ osd-unlock  解除鎖定時啟動，3 秒後結束
```

常駐程式超過 `interval_ms * 3 + 2000` 毫秒沒收到通知就自行結束，所以服務異常時不會殘留。

## 必須遵守

- **格式字串的寬字串一律用 `%ls`**，不要用 `%s` 或 `%S`，各種 C runtime 的解讀不同。
- **控制處理常式（`control_handler`）要很快返回**，會等待的工作放到其他執行緒，例如 `power.c`。
- **`mcp` 模式的 stdout 只能有 MCP 訊息**，處理要求時不能呼叫 `out()`。
- **不要讓外部輸入進入命令列**。MCP 工具的參數只能是固定選項或檢查過的數字。
- **不要放寬權限**：`%ProgramData%\hbservice` 只有 SYSTEM 和 Administrators 可以寫入；
  通知用的 event 只給登入者 `SYNCHRONIZE`；在使用者 session 執行的程式使用登入者的權限，不用 SYSTEM。
- **不要用 `Beep()` 取代 waveOut**。實測會延遲約 0.6 秒，而且聲音不完整。
- OSD 視窗不能搶焦點，滑鼠要能穿透（`OSD_EX_STYLE`）。
- log 只記 session 編號，不記使用者名稱。
- 要支援舊版 MinGW-w64（6.0）。標頭檔缺少的定義在程式中自行宣告，例如 `usage.c` 的 DXCore。

## 撰寫慣例

- 回覆使用者、註解、訊息和文件使用繁體中文；`hbservice.ini` 和 commit 訊息使用英文。
- 註解說明原因，不重複程式碼的內容。
- 檔案使用 UTF-8（無 BOM）和 LF。
- 新增或修改指令時，同步更新 `main.c` 的說明文字和 `README.md`；適合 AI 使用的，也考慮加到 `mcp.c` 的 `TOOLS`。
- 新增設定時，同步更新 `hbservice.ini`、`README.md`，並提供預設值，讓舊的設定檔可以繼續使用。
- 修改 `heartbeat.txt` 的欄位時，`util.c` 的寫入和讀取要一起改，並能讀取舊格式。

## 發布

1. 版本只寫在 `VERSION`（`x.y.z`）。README 的 `status` 範例也要更新。
2. commit 後建立 `vx.y.z` 標籤，一起推送。已發布的標籤不要移動。
3. 用該標籤的原始碼重新編譯到新的資料夾，不要直接使用 `build/` 裡的檔案。
4. zip 命名為 `hbservice-x.y.z-win-x64.zip`，包含 `hbservice.exe`、`hbservice.cdx.json`、`README.md`，
   以及原始碼中的 `hbservice.ini`（`build/` 裡的可能有使用者的設定）。
5. 另外附上 `.zip.sha256`，必須使用 LF 換行，否則 Linux 的 `sha256sum -c` 會失敗。
6. 發布後重新下載並核對雜湊值。

這是公開的 repo。推送前確認沒有個人路徑、信箱、電腦名稱或金鑰。

## 已知限制

- 剛開始發聲時，前兩聲可能靠得很近。
- 在 Linux 上編譯、dGPU、NPU，以及服務執行中的真實睡眠，都還沒有驗證過。
- 不支援遠端桌面的 session（解除鎖定提示除外，但沒有測試過）。
