# hbservice MCP 測試紀錄

設定方式請見 [README 的 MCP server 章節](../README.md#mcp-server)。

## 用 Claude 測試

### 準備

1. 在專案資料夾開新的 Claude Code session，並同意使用 `.mcp.json` 中的 hbservice。
2. 查詢類的工具可以直接測試。測試服務控制、beep 和 OSD 前，要先安裝服務，並在 UAC 視窗按「是」：

   ```powershell
   .\build\hbservice.exe install
   ```

   MCP 不提供安裝和移除功能。安裝後，服務會在開機時自動啟動。

輸入時請寫明「用 hbservice MCP」，並確認對話中呼叫的工具名稱是 `mcp__hbservice__status` 這種格式。
如果 Claude 是用 Bash 或 PowerShell 執行 `hbservice.exe`，就不算測到 MCP。

### 測試步驟與結果

測試日期：2026-12-25，版本 1.5.0，使用 Claude 桌面版的 Code 分頁。
查詢工具在安裝服務前測試，控制工具在安裝後測試。

#### 查詢（不需要 UAC）

| 輸入 | 工具 | 預期結果 | 實測 |
|---|---|---|---|
| 用 hbservice MCP 查服務狀態 | `status` | 顯示版本和服務狀態 | 通過：1.5.0，服務尚未安裝 |
| 用 hbservice MCP 查目前的使用率 | `usage` | 顯示當場取樣的使用率 | 通過：CPU 21.7%、RAM 74.9%、iGPU 15.1%，未偵測到 dGPU 和 NPU |
| 用 hbservice MCP 查最後一次 heartbeat | `heartbeat` | 顯示最後記錄的時間與使用率 | 通過：2026-12-24 18:06:27，第 11766 次 |
| 用 hbservice MCP 顯示最近 5 筆 log | `log` | 顯示 5 筆紀錄 | 通過：顯示 5 筆，最後一筆為「服務已移除」 |

服務未安裝時，`status` 只測到「尚未安裝」的情況，`heartbeat` 顯示的是服務停止前的最後一筆紀錄。

#### 控制（需要先安裝服務）

請依序測試：

| 輸入 | 工具 | 操作 | 預期結果 | 實測 |
|---|---|---|---|---|
| 用 hbservice MCP 啟動服務 | `start` | UAC 按「是」 | 狀態為執行中，beep 開啟時會聽到聲音 | 通過：執行中，PID 514740。當時 beep 設為關閉，所以沒有聲音 |
| 用 hbservice MCP 關閉 beep，再打開 | `set_beep` | 聽聲音 | 聲音立即停止，再恢復 | 通過：原本為關閉，改為先開啟再關閉，由使用者確認聲音 |
| 用 hbservice MCP 關閉 OSD，再打開 | `set_osd` | 看螢幕右上角 | 使用率消失，再出現 | 通過：由使用者確認畫面 |
| 用 hbservice MCP 重新啟動服務 | `restart` | UAC 按「是」 | 狀態為執行中，PID 改變 | 通過：PID 由 514740 變為 535000 |
| 用 hbservice MCP 停止服務 | `stop` | UAC 按「否」 | 回報已取消、沒有自動重試，服務仍在執行 | **未驗證**：見下方說明 |
| 用 hbservice MCP 停止服務 | `stop` | UAC 按「是」 | 狀態為已停止 | 通過：已停止，結束代碼 0 |

**取消 UAC 尚未驗證**：共嘗試 3 次（`stop` 兩次、`start` 一次），經使用者確認都是誤按「是」，所以都執行成功，沒有測到取消的情況。
可以在命令列單獨重測，在 UAC 視窗按「否」，應顯示「已取消，沒有執行 start。」：

```powershell
.\build\hbservice.exe start
```

設定檔不可寫入時（例如安裝在 `C:\Program Files`），`set_beep` 和 `set_osd` 也會顯示 UAC 視窗。

## 用 ChatGPT 桌面版測試

測試日期：2026-12-25，hbservice 1.5.0，ChatGPT 桌面版 26.1215.5372.0（Windows）。
設定方式請見 [README](../README.md#在-chatgpt-桌面版使用)。

| 步驟 | 預期結果 | 實測 |
|---|---|---|
| 在 `config.toml` 加入 hbservice，用 ChatGPT 內附的 `codex.exe mcp get hbservice` 檢查 | 顯示 `enabled: true` 和正確的路徑 | 通過 |
| 重新啟動 ChatGPT，在對話中使用 hbservice MCP | 可以連線並取得結果 | 通過：由使用者測試並回報成功 |

沒有逐項記錄在 ChatGPT 中測試了哪些工具。

## 測試後

不需要保留服務時，執行以下指令移除：

```powershell
.\build\hbservice.exe uninstall
```
