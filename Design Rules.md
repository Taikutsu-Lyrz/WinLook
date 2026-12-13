# WinLook Design Rules

## Surface and layout

- Start with the pill. Keep source selection, file-drop choices, conversion formats, progress, and results close to the action that opened them. Place durable preferences under All settings and plugin management under Plugins.
- Match the existing compact shell, rounded panel, and settings cards. Let content determine height, keep control widths stable, and allow long text to wrap or elide without shifting nearby controls.
- Anchor popups to their control on the originating display. Size their lists to the available screen area and scroll when needed. Use the system picker when the user chooses a file or folder.

## Theme and controls

- Use the shared `Theme` palette and existing controls in `src/control_center.cpp`. Preserve system, light, and dark modes. Use the shell for the base surface, cards and quick colors for controls, and the foreground and subtle colors for text.
- Use the shared Inter font (islandFont for compact type) and the existing text roles. Use `src/crisp_text.h` for app-drawn labels and buttons, including drop targets and notification initials. Use the grayscale font settings for editable text and shaped lyrics, and check the settled widgets at 125% and 150% scaling. Use plain text for filenames and metadata. Show the selected value on its trigger and keep supporting copy brief.
- Use `SelectorPopup` and `SelectorRow` for choice menus. Show the current choice, support keyboard navigation, dismiss on Escape and outside click, and return focus to the trigger where practical.
- Use the existing action buttons and icon family. Give the primary action stronger contrast, show focus for keyboard input, and keep disabled controls clearly distinguishable.

## Motion and verification

- Reuse the pill’s spring expansion and collapse and honor Windows animation preferences. Keep labels legible at fractional display scaling.
- Check light and dark themes, keyboard and pointer input, long labels, and the normal pill entry point. For conversion, verify that changing the format updates the trigger and that the chosen format reaches the conversion engine.
