# Agent Status adapters

In WinLook, open **All settings → Plugins → Agent Status**, then select **Install**. In the setup dialog, select the clients you use and click **Connect selected**. For DeepSeek Harness, use **auto** or enter the profile you want to connect. Setup requires Node.js. It preserves existing hook and plugin entries and saves a backup before changing a configuration file.

Restart the selected clients and open a session in each. In WinLook, select **Connect clients → Verify setup** to check the saved configuration and see when each adapter last reported in. If automatic setup fails, choose **Copy setup instructions**. The copied text includes commands you can run in PowerShell or paste into your agent. **Open adapter folder** opens the manual setup files below.

Click an agent notice to return to the running app or terminal. Hover to read a reply preview when hover expansion is enabled. The expanded card also has an **Open** button for each agent.

## Codex and Claude Code

These hooks require Node.js. Run `./New-HookConfig.ps1 -Client codex` or `./New-HookConfig.ps1 -Client claude` from this folder in PowerShell. Merge the generated entries into your existing hooks, keeping the other entries already present. Review the generated command before trusting it in the client.

- Codex reads the user hooks from `%USERPROFILE%\.codex\hooks.json` (or `%CODEX_HOME%\hooks.json`). The generated Windows command uses the PowerShell call operator to start Node.js from paths with spaces. If you connected an earlier version, reconnect from WinLook to repair the command, then review the eight updated hooks in Codex. The pill shows the chat title, elapsed time, and an activity label based on the hook event and tool name. Available events depend on the client version. Approvals are detected through `PermissionRequest`. The adapter does not observe App Server question requests from a separate client. [Codex hooks](https://learn.chatgpt.com/docs/hooks)
- Claude Code reads user hooks from `%USERPROFILE%\.claude\settings.json`. The adapter reports `AskUserQuestion` and permission prompts separately. [Claude Code hooks](https://code.claude.com/docs/en/hooks)

Enable **Allow Codex and Claude Code replies** in Agent Status to show the tool and arguments in a permission card. **Allow once** and **Deny** respond to the pending hook only. Requests travel over a local Windows pipe restricted to the current user. If WinLook is unavailable, the hook times out after 15 seconds, or the request is too large, the client handles the decision. Status notifications and questions cannot grant permission. Turn this off if you share your screen and tool inputs may be sensitive.

## OpenCode

For OpenCode 1.x, add the absolute file URL to `opencode.mjs` to the existing `plugin` array in `opencode.json` or `opencode.jsonc`. Keep the file beside `status.cjs`. For clients using the newer directory-based plugin configuration, add the adapter directory to `plugins`. Reload OpenCode after saving. [OpenCode 1.x plugins](https://opencode.ai/v1/docs/plugins/) · [Directory-based plugins](https://opencode.ai/docs/build/plugins/)

In WinLook's Agent Status details, enable **Allow OpenCode replies** if you want to respond from the expanded pill. The pill shows the requested action. Choose **Allow once** or **Deny**, or use **Review** for long requests. When OpenCode supplies proposed patterns, **Allow always** shows the exact patterns for confirmation. These can apply to future commands in the same project. [OpenCode approvals](https://opencode.ai/docs/permissions/#approvals) **Answer** shows every option. OpenCode controls whether you can pick several and whether you can type your own answer. Requests with incomplete details stay in OpenCode.

The pill shows the OpenCode chat title and elapsed time while a turn runs. Click the compact notice to return to OpenCode, or hover to read the reply preview if hover expansion is enabled. The expanded card also has an **Open OpenCode** button. Finished notices last ten seconds. Restart OpenCode after updating the adapter so WinLook can identify the window from the local process ID.

## Cursor

Cursor reads user hooks from `%USERPROFILE%\.cursor\hooks.json`. Connect selected adds the WinLook command beside any hooks already there and saves a backup first. To review the entries first, run `./New-HookConfig.ps1 -Client cursor` and merge only the generated commands. Cursor reloads the file automatically. Open an agent chat and send a short prompt. [Cursor hooks](https://cursor.com/docs/hooks)

The pill shows the first line of the opening prompt as the chat title, the elapsed time, and the current activity. A finished turn can show a short preview of the reply. Tool commands and the rest of the prompt stay in Cursor. WinLook answers Cursor’s permission hooks immediately with allow, so an existing deny from another hook still wins. Use **Open Cursor** to return to the running window.

## DeepSeek Harness

Automatic setup prefers an existing `desktop` profile and uses the CLI bundled with DeepSeek Harness when available. For a different profile, enter its name in WinLook. Installations with hot reload can connect while DeepSeek stays open. Verify setup to check for a live signal. The pill shows the session title when available, elapsed time, and the current activity and step. Successful turns can show a short preview of the final reply. Answer questions in DeepSeek Harness. [Local bundles](https://github.com/deepseek-ai/deepseek-harness/blob/master/docs/user/develop/basic/publish.md)

## Local data

Status goes to `%LOCALAPPDATA%\WinLook\AgentStatus`. Adapters write session status and the final segment of the project path. Codex, OpenCode, Cursor, and DeepSeek Harness also record the chat title, elapsed time, and up to 720 characters from the finished reply. OpenCode writes the details needed to show its active request and route an explicit reply. WinLook displays up to six sessions. Finished, failed, and interrupted notices expire after ten seconds for every harness. Stale active states expire after eight hours. Removing the plugin from WinLook stops monitoring. Remove the hook or plugin from each agent to stop its writes.
