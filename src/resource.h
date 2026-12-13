#pragma once

#ifndef WM_APP
#define WM_APP 0x8000
#endif

#define IDI_APP_ICON 101

// Custom application messages
#define WM_APP_TRAYICON          (WM_APP + 1)
#define WM_APP_STATE_DIRTY       (WM_APP + 2)
#define WM_APP_EXTERNAL_DOWNLOAD (WM_APP + 3)
#define WM_APP_EXTERNAL_GRAB     (WM_APP + 4)
#define WM_APP_DOWNLOAD_DONE     (WM_APP + 5)
#define WM_APP_COMPLETION_ACT    (WM_APP + 6)
#define WM_APP_CLIPBOARD_URL     (WM_APP + 7)
#define WM_APP_SHOW_MAIN         (WM_APP + 8)
#define WM_APP_OPEN_PROGRESS     (WM_APP + 9)
#define WM_APP_CLOSE_PROGRESS    (WM_APP + 10)

// Menu / toolbar command IDs
#define IDM_TASK_ADD             1001
#define IDM_TASK_BATCH           1002
#define IDM_TASK_GRABBER         1003
#define IDM_TASK_PAUSE_ALL       1004
#define IDM_TASK_CLEAR_DONE      1005
#define IDM_TASK_EXIT            1006

#define IDM_DL_RESUME            1101
#define IDM_DL_PAUSE             1102
#define IDM_DL_REDOWNLOAD        1103
#define IDM_DL_PROPS             1104
#define IDM_DL_PROGRESS          1105
#define IDM_DL_OPEN_FILE         1106
#define IDM_DL_OPEN_FOLDER       1107
#define IDM_DL_LOG_DUMP          1108
#define IDM_DL_DELETE_LIST       1109
#define IDM_DL_DELETE_DISK       1110

#define IDM_VIEW_BASKET          1201
#define IDM_VIEW_THEME           1202
#define IDM_VIEW_LANGUAGE        1203

#define IDM_TOOLS_SCHEDULER      1301
#define IDM_TOOLS_EXTENSION      1302
#define IDM_TOOLS_LOGS           1303
#define IDM_TOOLS_DUMP           1304
#define IDM_TOOLS_SETTINGS       1305

#define IDM_TRAY_SHOW            1401
#define IDM_TRAY_ADD             1402
#define IDM_TRAY_PAUSE_ALL       1403
#define IDM_TRAY_BASKET          1404
#define IDM_TRAY_EXIT            1405

#define IDM_QUEUE_MOVE_BASE      1600
