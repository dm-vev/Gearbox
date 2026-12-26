/* Shared Nokia E72 Symbian S60v3 FP2 Design Kit for Gearbox6 per-app mockups */
(function () {
  "use strict";

  const S = {
  "display": {
    "width": 320,
    "height": 240,
    "format": "RGB565",
    "locales": [
      "en",
      "ru"
    ]
  },
  "themes": {
    "zodium_graphite": {
      "name": "Zodium Graphite",
      "rgb888": {
        "base": "#3D3D3B",
        "metal": "#595957",
        "sheen": "#646563",
        "ink": "#FFFFFF",
        "dots": "#E3E3E2",
        "rim": "#29282B",
        "slot": "#484647",
        "value": "#706970",
        "accent": "#497CB0",
        "top": "#FFFFFF",
        "bottom": "#ECE8EE",
        "selected": "#000000",
        "inner": "#FFFAFF",
        "paper": "#FCFBFD",
        "popup": "#C6BFC7"
      },
      "rgb565": {
        "base": "0x39E7",
        "metal": "0x5ACA",
        "sheen": "0x632C",
        "ink": "0xFFFF",
        "dots": "0xE71C",
        "rim": "0x2945",
        "slot": "0x4A28",
        "value": "0x734E",
        "accent": "0x4BF6",
        "top": "0xFFFF",
        "bottom": "0xEF5D",
        "selected": "0x0000",
        "inner": "0xFFDF",
        "paper": "0xFFDF",
        "popup": "0xC5F8"
      }
    },
    "topaz_brown": {
      "name": "Topaz Brown",
      "rgb888": {
        "base": "#38251F",
        "metal": "#765442",
        "sheen": "#94755D",
        "ink": "#FFF9EE",
        "dots": "#F0DED0",
        "rim": "#2C1713",
        "slot": "#54392E",
        "value": "#805D4C",
        "accent": "#94542B",
        "top": "#FFFFFF",
        "bottom": "#ECE8EE",
        "selected": "#000000",
        "inner": "#FFFAFF",
        "paper": "#FCFBFD",
        "popup": "#C6BFC7"
      },
      "rgb565": {
        "base": "0x3923",
        "metal": "0x72A8",
        "sheen": "0x93AB",
        "ink": "0xFFDD",
        "dots": "0xF6FA",
        "rim": "0x28A2",
        "slot": "0x51C5",
        "value": "0x82E9",
        "accent": "0x92A5",
        "top": "0xFFFF",
        "bottom": "0xEF5D",
        "selected": "0x0000",
        "inner": "0xFFDF",
        "paper": "0xFFDF",
        "popup": "0xC5F8"
      }
    },
    "silver_white": {
      "name": "Silver White",
      "rgb888": {
        "base": "#B8B8BD",
        "metal": "#EDEDF1",
        "sheen": "#FFFFFF",
        "ink": "#24252B",
        "dots": "#59585F",
        "rim": "#75737D",
        "slot": "#D4D4DC",
        "value": "#DDDCE3",
        "accent": "#476990",
        "top": "#FFFFFF",
        "bottom": "#ECE8EE",
        "selected": "#000000",
        "inner": "#FFFAFF",
        "paper": "#FCFBFD",
        "popup": "#C6BFC7"
      },
      "rgb565": {
        "base": "0xBDD7",
        "metal": "0xEF7E",
        "sheen": "0xFFFF",
        "ink": "0x2125",
        "dots": "0x5ACB",
        "rim": "0x738F",
        "slot": "0xD6BB",
        "value": "0xDEFC",
        "accent": "0x4352",
        "top": "0xFFFF",
        "bottom": "0xEF5D",
        "selected": "0x0000",
        "inner": "0xFFDF",
        "paper": "0xFFDF",
        "popup": "0xC5F8"
      }
    }
  },
  "icons": [
    "calendar",
    "contacts",
    "log",
    "mesh",
    "internet",
    "telegram",
    "messaging",
    "media",
    "store",
    "aichat",
    "office",
    "email",
    "control_panel",
    "help",
    "terminal",
    "games",
    "files",
    "notes",
    "reader",
    "rss",
    "security",
    "profiles",
    "clock",
    "maps",
    "music",
    "swirl_badge",
    "voicemail_pill",
    "wifi_off",
    "chat_icon",
    "search_glass",
    "folder",
    "calc"
  ],
  "iconSizes": [
    36,
    32,
    24,
    16
  ],
  "menu": [
    {
      "id": "calendar",
      "en": "Calendar",
      "ru": "Календарь",
      "screen": "calendar"
    },
    {
      "id": "contacts",
      "en": "Contacts",
      "ru": "Контакты",
      "screen": "contacts"
    },
    {
      "id": "mesh",
      "en": "Mesh",
      "ru": "Сеть",
      "screen": "mesh",
      "classic": {
        "id": "log",
        "en": "Log",
        "ru": "Журнал"
      }
    },
    {
      "id": "telegram",
      "en": "Telegram",
      "ru": "Телеграм",
      "screen": "telegram",
      "classic": {
        "id": "internet",
        "en": "Internet",
        "ru": "Интернет"
      }
    },
    {
      "id": "messaging",
      "en": "Messaging",
      "ru": "Сообщения",
      "screen": "messaging"
    },
    {
      "id": "media",
      "en": "Media",
      "ru": "Медиа",
      "screen": "media"
    },
    {
      "id": "aichat",
      "en": "AI Assist",
      "ru": "Ассистент",
      "screen": "aichat",
      "classic": {
        "id": "store",
        "en": "Store",
        "ru": "Магазин"
      }
    },
    {
      "id": "office",
      "en": "Office",
      "ru": "Офис",
      "screen": "office_folder"
    },
    {
      "id": "email",
      "en": "Email",
      "ru": "Почта",
      "screen": "email_inbox"
    },
    {
      "id": "control_panel",
      "en": "Ctrl. panel",
      "ru": "Пан. упр.",
      "screen": "control_panel"
    },
    {
      "id": "terminal",
      "en": "Terminal",
      "ru": "Терминал",
      "screen": "terminal",
      "classic": {
        "id": "help",
        "en": "Help",
        "ru": "Справка"
      }
    },
    {
      "id": "games",
      "en": "Applications",
      "ru": "Приложения",
      "screen": "games_folder"
    }
  ],
  "folders": {
    "office_folder": [
      {
        "icon": "files",
        "id": "files",
        "en": "Files",
        "ru": "Файлы"
      },
      {
        "icon": "notes",
        "id": "notes",
        "en": "Notes",
        "ru": "Заметки"
      },
      {
        "icon": "reader",
        "id": "reader",
        "en": "Reader",
        "ru": "Чтение"
      },
      {
        "icon": "rss",
        "id": "rss",
        "en": "RSS",
        "ru": "RSS"
      },
      {
        "icon": "calc",
        "id": "calc",
        "en": "Calculator",
        "ru": "Кальк."
      },
      {
        "icon": "calc",
        "id": "converter",
        "en": "Converter",
        "ru": "Конвертер"
      }
    ],
    "control_panel": [
      {
        "icon": "profiles",
        "id": "profiles",
        "en": "Profiles",
        "ru": "Режимы"
      },
      {
        "icon": "folder",
        "id": "themes",
        "en": "Themes",
        "ru": "Темы"
      },
      {
        "icon": "swirl_badge",
        "id": "effects",
        "en": "Theme effects",
        "ru": "Эффекты"
      },
      {
        "icon": "contacts",
        "id": "language",
        "en": "Language",
        "ru": "Язык"
      },
      {
        "icon": "security",
        "id": "security",
        "en": "Security • 2FA",
        "ru": "Защита • 2FA"
      },
      {
        "icon": "control_panel",
        "id": "recovery",
        "en": "Fastboot / Recovery",
        "ru": "Загрузка"
      }
    ],
    "games_folder": [
      {
        "icon": "folder",
        "id": "emulators",
        "en": "Emulators",
        "ru": "Эмуляторы"
      },
      {
        "icon": "games",
        "id": "arcade",
        "en": "Arcade",
        "ru": "Аркада"
      },
      {
        "icon": "terminal",
        "id": "roguelike",
        "en": "Roguelike",
        "ru": "Рогалик"
      }
    ],
    "emulators": [
      {
        "icon": "games",
        "id": "gb",
        "en": "GB",
        "ru": "GB"
      },
      {
        "icon": "games",
        "id": "nes",
        "en": "NES",
        "ru": "NES"
      },
      {
        "icon": "games",
        "id": "chip-8",
        "en": "CHIP-8",
        "ru": "CHIP-8"
      },
      {
        "icon": "games",
        "id": "z3",
        "en": "Z3",
        "ru": "Z3"
      }
    ],
    "media": [
      {
        "icon": "music",
        "id": "music",
        "en": "Music player",
        "ru": "Музыка"
      },
      {
        "icon": "media",
        "id": "equalizer",
        "en": "Equaliser",
        "ru": "Эквалайзер"
      },
      {
        "icon": "maps",
        "id": "maps",
        "en": "Maps",
        "ru": "Карты"
      },
      {
        "icon": "clock",
        "id": "clock",
        "en": "Clock",
        "ru": "Часы"
      },
      {
        "icon": "search_glass",
        "id": "search",
        "en": "Search",
        "ru": "Поиск"
      },
      {
        "icon": "media",
        "id": "gallery",
        "en": "Gallery",
        "ru": "Галерея"
      },
      {
        "icon": "internet",
        "id": "browser",
        "en": "Web",
        "ru": "Интернет"
      }
    ]
  },
  "screens": {
    "standby_business": "Active standby|Рабочий режим",
    "standby_personal": "Personal|Личный режим",
    "standby_basic": "Basic home|Обычный режим",
    "menu_grid": "Menu|Меню",
    "menu_list": "Menu list|Список",
    "options_popup": "Options|Функции",
    "task_switcher": "Open applications|Открытые прил.",
    "contacts": "Contacts|Контакты",
    "messaging": "Text message|Сообщение",
    "email_inbox": "Google Mail|Почта",
    "telegram": "Telegram|Телеграм",
    "mesh": "LoRa Mesh|Сеть LoRa",
    "aichat": "AI Assist|Ассистент",
    "calendar": "Day|День",
    "calendar_week": "Week|Неделя",
    "calendar_agenda": "Agenda|Повестка",
    "clock": "Clock|Часы",
    "maps": "Maps|Карты",
    "maps_popup": "Map options|Меню карты",
    "music": "Music library|Фонотека",
    "equalizer": "Equaliser|Эквалайзер",
    "terminal": "Terminal|Терминал",
    "search": "Search|Поиск",
    "settings": "Settings|Настройки",
    "control_panel": "Ctrl. panel|Панель упр.",
    "office_folder": "Office|Офис",
    "games_folder": "Applications|Приложения",
    "media": "Media|Медиа",
    "emulators": "Emulators|Эмуляторы",
    "calc": "Calculator|Калькулятор",
    "converter": "Converter|Конвертер",
    "email_compose": "New e-mail|Новое письмо",
    "contact_detail": "Contacts • Search|Контакты • Поиск",
    "menu_classic": "E72 grid|Сетка E72",
    "list_classic": "E72 list|Список E72",
    "files": "File manager|Дисп. файлов",
    "notes": "Notes|Заметки",
    "reader": "Reader|Чтение",
    "rss": "RSS feeds|Каналы RSS",
    "security": "Security|Защита",
    "profiles": "Profiles|Режимы",
    "recovery": "Fastboot / Recovery|Загрузка",
    "arcade": "Arcade|Аркада",
    "roguelike": "Roguelike|Рогалик",
    "gb": "Game Boy",
    "nes": "NES",
    "chip-8": "CHIP-8",
    "z3": "Z3",
    "talking": "Talking theme|Озвучивание",
    "standby_classic": "E72 standby|Ожидание E72",
    "gallery": "Gallery|Галерея",
    "browser": "Web|Интернет",
    "browser_toolbar": "Browser toolbar|Панель браузера",
    "maps_route": "Route|Маршрут",
    "maps_view": "Map view|Вид карты"
  },
  "layout": {
    "status": [
      0,
      0,
      320,
      23
    ],
    "title": [
      32,
      17
    ],
    "dateRight": [
      272,
      17
    ],
    "battery": [
      301,
      8,
      5,
      8
    ],
    "bars": [
      313,
      1,
      5,
      2,
      3,
      7
    ],
    "softkeys": [
      0,
      216,
      320,
      24
    ],
    "softAnchors": [
      2,
      214,
      318,
      236
    ],
    "clock": [
      3,
      26,
      58,
      57
    ],
    "shortcuts": [
      76,
      24,
      39,
      35,
      6
    ],
    "rows": [
      65,
      62,
      254,
      23,
      5
    ],
    "separators": [
      61,
      84,
      107,
      130,
      153
    ],
    "pill": [
      234,
      196,
      76,
      23
    ],
    "grid": [
      0,
      24,
      80,
      62,
      4,
      3
    ],
    "gridCard": [
      1,
      1,
      78,
      64
    ],
    "gridIcon": [
      18,
      1,
      44,
      44
    ],
    "gridLabel": [
      40,
      59
    ],
    "running": [
      3,
      11
    ],
    "list": [
      2,
      27,
      307,
      36,
      5
    ],
    "listCard": [
      0,
      0,
      307,
      36
    ],
    "listIcon": [
      36,
      2,
      32,
      32
    ],
    "listText": [
      101,
      25
    ],
    "scrollbar": [
      311,
      27,
      6,
      183
    ],
    "compact": [
      2,
      28,
      307,
      30,
      6
    ],
    "search": [
      0,
      189,
      320,
      30
    ],
    "settings": [
      2,
      27,
      307,
      61,
      3
    ],
    "popup": [
      76,
      55,
      197,
      155
    ],
    "switcher": [
      22,
      62,
      276,
      113
    ],
    "sms": [
      3,
      98,
      304,
      24,
      6
    ],
    "inbox": [
      0,
      48,
      311,
      69,
      3
    ],
    "compose": [
      35,
      44,
      257,
      26
    ],
    "chat": [
      3,
      27,
      305,
      28
    ],
    "editor": [
      4,
      175,
      312,
      40
    ],
    "day": [
      38,
      21,
      282,
      34
    ],
    "week": [
      38,
      40,
      277,
      34
    ],
    "weekCols": [
      38,
      66,
      93,
      121,
      150,
      260,
      288,
      315
    ],
    "agenda": [
      0,
      21,
      320,
      22
    ],
    "zoom": [
      304,
      40,
      13,
      161
    ],
    "scale": [
      2,
      228,
      317,
      9
    ],
    "shell": [
      0,
      23,
      320,
      193
    ],
    "calc": [
      4,
      29,
      255,
      126
    ],
    "converter": [
      1,
      88,
      309,
      31
    ],
    "leaf": [
      2,
      28,
      307,
      36,
      5
    ],
    "document": [
      0,
      23,
      320,
      168
    ],
    "talking": [
      1,
      27,
      318,
      46,
      4
    ],
    "music": [
      2,
      28,
      307,
      30,
      6
    ],
    "mapTitle": [
      0,
      0,
      320,
      36
    ],
    "clockDetail": [
      8,
      33,
      58,
      57
    ],
    "clockText": [
      83,
      51,
      23
    ],
    "searchRows": [
      44,
      93,
      117,
      141,
      165
    ],
    "gridLabelOffsets": [
      0,
      2,
      5
    ],
    "gridCardOffsets": [
      0,
      0,
      3
    ],
    "gridIconOffsets": [
      0,
      2,
      4
    ],
    "avatar": [
      262,
      67,
      50,
      51
    ],
    "gallery": [
      73,
      26,
      174,
      130
    ],
    "browser": [
      0,
      21,
      320,
      198
    ],
    "toolbar": [
      69,
      117,
      233,
      35
    ],
    "compass": [
      3,
      177,
      44,
      44
    ],
    "gridOpticalOffsets": [
      [
        0,
        -1
      ],
      [
        0,
        -1
      ],
      [
        -1,
        -1
      ],
      [
        -3,
        1
      ],
      [
        0,
        0
      ],
      [
        1,
        0
      ],
      [
        -2,
        0
      ],
      [
        -4,
        2
      ],
      [
        0,
        2
      ],
      [
        -1,
        2
      ],
      [
        -2,
        2
      ],
      [
        -2,
        3
      ]
    ],
    "gridSelectedBaselineMax": 59,
    "listPitch": 36,
    "listRowHeight": 36,
    "inboxScroll": [
      313,
      49,
      5,
      169
    ],
    "contactScroll": [
      311,
      27,
      6,
      152
    ],
    "taskCell": [
      30,
      90,
      61,
      79,
      66
    ],
    "popupRow": [
      80,
      61,
      178,
      23,
      6
    ],
    "statusTint": "#ffffff08",
    "softInnerClock": 209,
    "mapMarker": [
      160,
      120
    ],
    "pillIcon": [
      261,
      197,
      22
    ],
    "gridActivity": [
      57,
      -1,
      16,
      16,
      3
    ],
    "dateHeaders": [
      48,
      117,
      186
    ],
    "standbyText": [
      91,
      80,
      23
    ],
    "compactText": [
      36,
      51,
      30
    ],
    "settingsValue": [
      130,
      61,
      175,
      21,
      61
    ],
    "chatBaselines": [
      76,
      98,
      131,
      153
    ],
    "messageLines": [
      98,
      122,
      146,
      170,
      194,
      218
    ],
    "selection": {
      "radius": 4,
      "rimPx": 1,
      "innerPx": 1,
      "stops": [
        "#FFFFFF",
        "#F9F6FC",
        "#FFFCFF",
        "#F2EEF5",
        "#ECE8EE"
      ]
    },
    "wallpaper": {
      "axis": [
        64,
        274,
        222,
        -43
      ],
      "stops": [
        0,
        0.72,
        1
      ]
    }
  },
  "fonts": {
    "family": "\"DejaVu Sans\", Arial, sans-serif",
    "title": [
      16,
      400,
      0.83
    ],
    "date": [
      16,
      200,
      0.9
    ],
    "soft": [
      16,
      400,
      0.79
    ],
    "time": [
      14,
      400,
      0.88
    ],
    "grid": [
      14,
      400,
      0.74
    ],
    "standby": [
      16,
      200,
      0.87
    ],
    "row": [
      17,
      400,
      0.91
    ],
    "body": [
      16,
      400,
      0.87
    ],
    "small": [
      13,
      400,
      0.86
    ],
    "mono": [
      14,
      400,
      1
    ],
    "selected": [
      14,
      700,
      0.68
    ]
  },
  "animations": {
    "fps": 30,
    "tickMs": 33,
    "menu": {
      "durationMs": 180,
      "easing": "outCubic",
      "from": {
        "spread": 0.18,
        "scale": 0.32,
        "alpha": 0
      },
      "to": {
        "spread": 1,
        "scale": 1,
        "alpha": 1
      },
      "origin": [
        160,
        117
      ],
      "reverse": "time",
      "opacity": "single layer per icon"
    },
    "focus": {
      "durationMs": 110,
      "easing": "outCubic",
      "from": "previous rect",
      "to": "current rect"
    },
    "popup": {
      "durationMs": 140,
      "easing": "outQuad",
      "from": [
        0,
        164,
        0
      ],
      "to": [
        0,
        0,
        1
      ]
    },
    "mode": {
      "durationMs": 180,
      "easing": "inOutCubic",
      "from": [
        0,
        320
      ],
      "to": [
        -320,
        0
      ]
    },
    "folder": {
      "durationMs": 160,
      "easing": "outCubic",
      "from": [
        0.24,
        0
      ],
      "to": [
        1,
        1
      ],
      "origin": "focused cell center"
    },
    "swirl": {
      "durationMs": 1200,
      "easing": "linear",
      "from": 0,
      "to": 360,
      "loop": true,
      "frames": 36
    }
  },
  "shortcuts": {
    "business": [
      "messaging",
      "clock",
      "maps",
      "notes",
      "internet",
      "switch"
    ],
    "personal": [
      "music",
      "messaging",
      "maps",
      "games",
      "telegram",
      "switch"
    ],
    "rows": [
      "email",
      "messaging",
      "calendar",
      "chat_icon",
      "wifi_off"
    ]
  }
};
  window.E72_SPEC = S;

  const L = S.layout;
  const W = "#ffffff";
  const K = "#080810";
  const graphite = "zodium_graphite";

  function canvas(w=320,h=240){
  const el=document.createElement('canvas')
  el.width=w
  el.height=h
  return el
}
function brushes(c){
  function gradient(y,h,...colors){
    const g=c.createLinearGradient(0,y,0,y+h)
    colors.forEach((v,i)=>g.addColorStop(i/(colors.length-1),v))
    return g
  }
  function paint(p,fill,border,width=1){
    if(fill){c.fillStyle=fill;c.fill(p)}
    if(border){c.strokeStyle=border;c.lineWidth=width;c.stroke(p)}
  }
  function box(x,y,w,h,fill,r=0,border,width){
    if(!r&&!border){c.fillStyle=fill;c.fillRect(x,y,w,h);return}
    const p=new Path2D()
    p.roundRect(x,y,w,h,r)
    paint(p,fill,border,width)
  }
  function oval(x,y,rx,ry,fill,border,width){
    const p=new Path2D()
    p.ellipse(x,y,rx,ry,0,0,Math.PI*2)
    paint(p,fill,border,width)
  }
  function path(d,...args){paint(new Path2D(d),...args)}
  function line(x,y,u,v,col,width=1){path('M'+x+' '+y+'L'+u+' '+v,null,col,width)}
  return {gradient,box,oval,path,line}
}
function artwork(c,id){
  const {gradient:g,box:b,oval:o,path:p,line:l}=brushes(c)
  const blue=g(3,38,'#539bff','#1454d1','#052390'),silver=g(3,38,W,'#e1deec','#9090a3'),
        gold=g(10,30,'#ffec77','#ffbd00','#f69b00'),lime=g(1,38,'#c1ed11','#66b000','#306600'),
        red=g(5,32,'#ff4242','#e00012','#850000'),dark='#242631',edge='#0008'
  function shine(x,y,w,h){b(x,y,w,h,g(y,h,'#ffffff8c','#ffffff06'),2)}
  function type(t,x,y,size,color,weight=700){
    c.fillStyle=color;c.font=weight+' '+size+'px Arial, sans-serif';c.textAlign='center';c.fillText(t,x,y)
  }
  function envelope(){
    b(2,11,40,28,gold,1,'#ac6b00')
    p('M2 38L22 20L42 38',g(20,18,'#efa012','#ffda31','#ffab00'),'#bd7906')
    p('M2 12L22 29L42 12Z',g(11,17,'#ffe335','#ffbd00'),'#985b00')
    l(3,11.5,41,11.5,'#ffffb3')
    l(3,13,22,29,'#fff6a2')
  }
  function note(){
    p('M21 33V6L35 11V17L25 13V34C25 42 13 43 12 37C11 33 16 31 21 33Z',g(6,34,'#f91a82','#ff52a8','#c30058'),edge)
    o(17,35,3,1,'#ff91c0')
  }
  function globe(){
    o(22,22,20,20,g(2,40,'#8dc6ff','#4289ea','#1546b7'),'#163f83')
    p('M3 16L7 11 11 9 10 5 17 3 19 5 16 10 14 9 10 15 13 17 16 14 19 17 18 21 21 23 23 28 20 31 18 38 15 37 14 30 10 28 9 23 6 22Z M22 3L29 4 35 7 32 10 27 9 30 13 34 12 39 15 41 21 38 24 36 20 33 21 30 29 27 32 26 25 22 24 21 19 26 15 24 13 20 12 22 9 20 7Z M35 31L40 29 37 35 32 38 30 36Z',lime,'#528800',0.6)
    o(19,11,13,7,g(4,14,'#fff6','#fff0'))
  }
  function calculator(){
    b(2,3,24,36,blue,2,dark)
    b(4,6,20,10,'#c3dfff',1,'#2c4264')
    type('12',17,14,9,K)
    for(let i=0;i<12;i++)b(5+i%3*6,19+Math.floor(i/3)*4.5,4,3,W,1)
  }
  c.lineJoin='round'
  switch(id){
    case 'calendar':
      b(3,4,38,36,silver,2,'#585861')
      b(6,6,32,28,'#fffafd',1,'#bab9c2')
      b(6,6,32,5,red)
      for(const x of [11,33]){o(x,8,2,2,dark);b(x-1.6,0.5,3,9,silver,1.5,'#646473',.7)}
      for(let y=13;y<34;y+=5)b(7,y,30,1,'#dad8df88')
      p('M32 34L38 28H32Z','#bebdce')
      type('12',22,30,19,'#e40015')
      break
    case 'contacts':
      b(7,4,31,37,blue,2,'#112759')
      shine(9,5,28,12)
      for(let y=8;y<37;y+=8)b(3,y,8,3,silver,1.3,'#151830')
      o(23,16,5.5,5.5,g(11,10,W,'#ade3ff'),'#22599a')
      p('M14 33Q14 23 23 23Q32 23 32 33Q23 36 14 33Z',g(23,11,W,'#99d6ff'),'#005395')
      break
    case 'log':case 'mesh':
      p('M7 4H18V19H25L12 37L-1 19H7Z',lime,edge,.7)
      p('M25 42V26H18L31 8L44 26H36V42Z',g(8,33,'#58caff','#0077ff','#1542d4'),edge,.7)
      l(8,5,8,19,'#fff6');l(31,9,20,25,'#fff6')
      break
    case 'internet':case 'telegram':
      globe()
      if(id==='telegram'){
        o(31,31,12,12,g(19,24,'#65d9ff','#057bc7'),'#0a5985')
        p('M21 31L40 23L36 39L30 34L27 37L26 33Z',W)
        p('M26 33L37 26L29 34L27 37Z','#9ed2f0')
      }
      break
    case 'messaging':
      c.save();c.translate(2,7);c.rotate(-.27)
      b(3,1,32,24,'#ffc125',1,'#b17f14')
      b(5,3,28,20,'#fff3c9')
      b(22,5,9,7,blue);c.restore()
      c.save();c.translate(0,2);envelope();c.restore()
      break
    case 'media':
      c.save();c.translate(0,-2)
      b(2,10,31,30,g(10,30,'#f5f4fb','#3c3b4b','#aaaab6'),1,dark)
      for(let x=4;x<32;x+=7)for(let y of [12,35])b(x,y,4,3,dark)
      b(3,17,28,16,dark);b(5,17,10,16,'#ccc')
      b(12,21,28,21,W,1,edge);b(14,23,24,17,g(23,17,'#97e3ff',W,'#4ba400'))
      p('M14 38Q21 27 29 33L38 27V40H14Z',lime)
      c.save();c.translate(7,3);c.scale(1,.84);note();c.restore();c.restore()
      break
    case 'store':case 'aichat':
      p('M6 13H38L41 42H3Z',g(13,29,'#54baff','#006ec4','#01217d'),'#123567')
      p('M13 18Q14 -9 24 3Q29 5 31 18',null,'#0006',3)
      p('M13 17Q14 -9 24 3Q29 5 31 17',null,W,2)
      shine(7,14,30,11)
      type(id==='store'?'ovi':'AI',22,35,18,W)
      break
    case 'office':case 'calc':case 'notes':
      if(id!=='notes'){c.save();if(id==='calc'){c.translate(6,0);c.scale(1.13,1.06)}calculator();c.restore()}
      if(id!=='calc'){
        c.save();c.translate(id==='office'?23:11,id==='office'?14:2);c.rotate(.36)
        if(id==='notes')c.scale(1.6,1.35)
        b(0,0,22,23,g(0,23,'#ffe466','#ffbe00'),1,'#895900')
        for(let i=0;i<3;i++)b(4,7+i*4,i===2?9:14,1,'#995500')
        p('M16 23L22 17L16 18Z','#ffe586')
        c.restore()
      }
      break
    case 'email':
      b(5,4,34,34,g(4,35,W,'#ddd7e5'),4,'#898493')
      shine(6,5,32,14);type('@',22,29,25,'#477afa')
      break
    case 'control_panel':
      b(15,4,13,6,null,2,dark,3);b(3,8,38,27,red,2,'#52000b')
      shine(4,9,36,8)
      for(let x of [8,33])b(x,14,3,10,dark,1)
      p('M37 43L20 26Q10 27 12 15L18 21L23 16L17 11Q28 9 26 21L43 37Z',silver,'#272634')
      p('M37 43L25 31L31 25L43 37Z',blue,'#14255a')
      break
    case 'help':case 'terminal':
      o(22,22,19,19,blue,'#141a52')
      o(22,13,15,9,g(4,19,'#ffffff85','#fff0'))
      if(id==='help')type('?',22,34,33,W)
      else p('M11 14L19 22L11 30M21 30H33',null,W,3)
      break
    case 'games':
      for(let i=0;i<4;i++){
        const x=3+i%2*18,y=3+Math.floor(i/2)*18
        b(x,y,17,17,i?g(y,17,'#e1deea','#a7a4b7','#737184'):g(3,17,'#5da6ff','#0534c5'),3,dark)
        shine(x+1,y+1,15,7)
      }
      break
    case 'files':case 'folder':
      p('M2 36V8H16L21 13H39V36Z',gold,'#875800')
      b(6,11,29,21,silver,1,dark)
      p('M2 37L6 17H43L38 37Z',id==='folder'?blue:gold,edge)
      l(7,18,42,18,W)
      break
    case 'reader':case 'rss':
      b(6,3,31,38,id==='reader'?silver:g(3,38,'#ffbd3c','#f56b00'),3,dark)
      if(id==='reader'){for(let i=12;i<35;i+=5)b(11,i,20,2,i===12?'#ba0009':dark)}
      else {o(13,33,3,3,W);p('M11 21Q22 21 23 34M11 12Q31 12 32 34',null,W,4)}
      break
    case 'security':
      b(12,4,20,26,null,10,dark,6);b(12,4,20,26,null,10,silver,4)
      b(6,17,32,24,gold,3,dark);o(22,27,4,4,K);b(20,27,4,9,K)
      break
    case 'profiles':case 'wifi_off':
      o(22,10,7,8,gold,dark,2)
      p('M7 39L13 28V18H31V28L37 39Z',id==='profiles'?lime:blue,W,2)
      break
    case 'clock':
      o(22,22,20,20,silver,dark);o(22,22,16,16,g(6,32,W,'#dbd9dd'),edge)
      for(let i=0;i<12;i++){let a=i*Math.PI/6;o(22+14*Math.cos(a),22+14*Math.sin(a),1,1,dark)}
      p('M14 13L22 22L32 16',null,K,2);l(22,22,17,33,'#e00010',1.5)
      break
    case 'maps':
      o(22,22,20,20,silver,dark);o(22,22,17,17,lime,dark)
      p('M11 11L26 18L18 26Z','#f60000',W);p('M33 33L26 18L18 26Z',silver,W)
      o(22,22,2,2,dark)
      break
    case 'music':note();break
    case 'swirl_badge':
      o(22,22,20,20,'#191a1c','#070707',2)
      for(let i=0;i<8;i++){
        c.save();c.translate(22,22);c.rotate(i*Math.PI/4)
        p('M-3 -17Q3 -20 9 -15L3 -4L-4 -6Z',i%3?g(-18,14,W,'#8e8d90'):'#6ac319','#141414',1.5)
        c.restore()
      }
      o(22,22,4,4,'#282626')
      break
    case 'voicemail_pill':
      p('M2 7H42V34H19L20 41L12 34H2Z',gold,K,2)
      b(7,11,30,17,silver,3,dark)
      l(14,24,30,24,K,2)
      for(let x of [14,30])o(x,20,4,4,W,K,2)
      break
    case 'chat_icon':globe();p('M13 35L29 16L40 24L21 41Z',blue,K,2);break
    case 'search_glass':
      l(5,40,21,23,dark,9);l(5,39,21,22,silver,6)
      o(28,16,14,14,silver,'#5d5056');o(28,16,11,11,g(5,22,'#4facf6',W,'#76beee'),'#888')
      break
    default:throw new RangeError(id)
  }
}
function renderE72Icon(id,size=36){
  const el=canvas(size,size),c=el.getContext('2d')
  c.scale(size/44,size/44)
  artwork(c,id)
  return el
}
const iconCache=new Map()
function stamp(c,id,x,y,size,angle=0){
  const key=id+':'+size
  if(!iconCache.has(key))iconCache.set(key,renderE72Icon(id,size))
  c.save()
  c.translate(x+size/2,y+size/2)
  if(angle)c.rotate(angle)
  c.shadowColor='#0009';c.shadowBlur=size/22;c.shadowOffsetY=Math.ceil(size/26)
  c.drawImage(iconCache.get(key),-size/2,-size/2)
  c.restore()
}
function renderE72Wallpaper(themeId=graphite){
  const el=canvas(),c=el.getContext('2d'),t=S.themes[themeId].rgb888
  const g=c.createLinearGradient(...L.wallpaper.axis)
  g.addColorStop(0,t.base);g.addColorStop(.72,t.metal);g.addColorStop(1,t.sheen)
  c.fillStyle=g;c.fillRect(0,0,320,240)
  const im=c.getImageData(0,0,320,240)
  for(let y=0;y<240;y++)for(let x=0;x<320;x++){
    const i=4*(y*320+x),d=((x*43+y*37+x*y*3)%11-5)*.42+Math.sin((x-y)*2.6)
    for(let k=0;k<3;k++)im.data[i+k]+=d
  }
  c.putImageData(im,0,0)
  return el
}

  const wallpapers = new Map();

  function getWallpaper(themeId) {
    const key = S.themes[themeId] ? themeId : graphite;
    if (!wallpapers.has(key)) {
      wallpapers.set(key, renderE72Wallpaper(key));
    }
    return wallpapers.get(key);
  }

  function createScreen(themeId) {
    const theme = S.themes[themeId] ? themeId : graphite;
    const t = S.themes[theme].rgb888;
    const light = theme === "silver_white";
    const el = canvas(320, 240);
    const c = el.getContext("2d");
    const { gradient: g, box: b, oval: o, path: p, line: l } = brushes(c);

    c.drawImage(getWallpaper(theme), 0, 0);

    function text(s, x, y, font, color, width, align) {
      const fk = font && S.fonts[font] ? font : "body";
      const [size, weight, scale] = S.fonts[fk];
      const str = String(s == null ? "" : s);
      const col = color || t.ink;
      const maxW = width == null ? 310 : width;
      c.save();
      c.font = weight + " " + size + "px " + (fk === "mono" ? '"DejaVu Sans Mono", monospace' : S.fonts.family);
      const measured = Math.max(1, c.measureText(str).width);
      c.translate(x, y);
      c.scale(Math.min(scale, maxW / measured), 1);
      c.textAlign = align || "left";
      c.fillStyle = col;
      if (fk === "row" || fk === "soft" || fk === "grid") {
        c.lineWidth = 0.28;
        c.strokeStyle = col;
        c.strokeText(str, 0, 0);
      }
      c.fillText(str, 0, 0);
      c.restore();
    }

    function textWidth(s, font, maxWidth) {
      const fk = font && S.fonts[font] ? font : "body";
      const [size, weight, scale] = S.fonts[fk];
      c.save();
      c.font = weight + " " + size + "px " + (fk === "mono" ? '"DejaVu Sans Mono", monospace' : S.fonts.family);
      const measured = c.measureText(String(s == null ? "" : s)).width;
      c.restore();
      const sFactor = maxWidth == null ? scale : Math.min(scale, maxWidth / Math.max(1, measured));
      return measured * sFactor;
    }

    function card(x, y, w, h, radius) {
      const r = radius == null ? 4 : radius;
      b(x, y, w, h, t.rim, r);
      b(x + 1, y + 1, w - 2, h - 2, t.inner, Math.max(1, r - 1));
      b(x + 2, y + 2, w - 4, h - 4, g(y + 2, h - 4, ...L.selection.stops), Math.max(1, r - 2));
    }

    function paper(x, y, w, h, r) {
      if (x == null) { x = 0; y = 22; w = 320; h = 196; r = 0; }
      b(x, y, w, h, t.paper, r || 0);
      if (r) {
        c.strokeStyle = t.rim;
        c.lineWidth = 1;
        c.beginPath();
        c.roundRect(x + 0.5, y + 0.5, w - 1, h - 1, r);
        c.stroke();
      }
    }

    function bevelBox(x, y, w, h, topCol, botCol, borderCol, r) {
      b(x, y, w, h, g(y, h, topCol || "#ffffff", botCol || "#e4e0e8"), r == null ? 2 : r, borderCol || "#8a8690", 1);
    }

    function inputBox(x, y, w, h, value, hint, focused) {
      b(x, y, w, h, "#ffffff", 2, focused ? t.accent : "#86838d", focused ? 1.5 : 1);
      l(x + 2, y + 1.5, x + w - 2, y + 1.5, "#0000001c", 1);
      const padX = 7;
      const baseY = Math.round(y + h / 2 + 5);
      if (value != null && value !== "") {
        text(value, x + padX, baseY, "small", "#16161b", w - padX * 2);
      } else if (hint) {
        text(hint, x + padX, baseY, "small", "#8a8690", w - padX * 2);
      }
    }

    function progressBar(x, y, w, h, ratio, fillTop, fillBot) {
      const clamped = Math.max(0, Math.min(1, ratio));
      b(x, y, w, h, g(y, h, "#303033", "#4c4c50"), Math.min(3, h / 2), "#1e1e22", 1);
      const fw = Math.round((w - 2) * clamped);
      if (fw > 0) {
        b(x + 1, y + 1, fw, h - 2, g(y + 1, h - 2, fillTop || "#7bb1e6", fillBot || "#3368a0"), Math.min(2, (h - 2) / 2));
        l(x + 2, y + 2, x + fw, y + 2, "#ffffff66", 1);
      }
    }

    function dots(x, y, end, color) {
      const col = color || t.dots;
      for (let dx = x; dx < end; dx += 2) {
        b(dx, y, 1, 1, col);
      }
    }

    function tabs(items, activeIdx, y) {
      const ty = y == null ? 22 : y;
      const h = 23;
      const w = Math.floor(320 / items.length);
      b(0, ty, 320, h, g(ty, h, "#2d2d30", "#3d3d40"));
      items.forEach((label, i) => {
        const x = i * w;
        const tw = i === items.length - 1 ? 320 - x : w;
        if (i === activeIdx) {
          b(x + 1, ty + 1, tw - 2, h - 1, g(ty + 1, h - 1, "#ffffff", "#e9e5ec"), 2);
          b(x + 1, ty + h - 2, tw - 2, 2, "#e9e5ec");
          text(label, x + tw / 2, ty + 16, "small", "#111114", tw - 6, "center");
        } else {
          text(label, x + tw / 2, ty + 16, "small", "#e3e3e6", tw - 6, "center");
          if (i < items.length - 1 && i + 1 !== activeIdx) {
            l(x + tw - 0.5, ty + 5, x + tw - 0.5, ty + h - 5, "#6b6b70", 1);
          }
        }
      });
      l(0, ty + h - 0.5, 320, ty + h - 0.5, "#232326", 1);
      return ty + h;
    }

    function status(title, opts) {
      const o2 = opts || {};
      const badge = o2.badge != null ? o2.badge : "LoRa";
      const bars = o2.bars != null ? o2.bars : 4;
      const battery = o2.battery != null ? o2.battery : 4;
      const showWifi = !!o2.wifi;
      const rightText = o2.rightText || null;

      b(0, 0, 320, 21, g(0, 21, "#1e1e20d8", "#323235d8"));
      l(0, 21.5, 320, 21.5, "#ffffff2e", 1);

      // Left 5-bar LoRa signal indicator (clean, crisp Nokia E72 geometry)
      for (let i = 0; i < 5; i++) {
        const bh = 3 + i * 2;
        const bx = 5 + i * 3;
        const by = 16 - bh;
        b(bx, by, 2, bh, i < bars ? "#f2f3f5" : "#66676b");
      }
      if (badge) {
        text(badge, 23, 15, "small", "#dcdde0", 36);
      }
      const titleX = badge ? 54 : 26;
      text(title, titleX, 16, "title", "#ffffff", rightText ? 175 : 228);

      if (rightText) {
        text(rightText, 286, 15, "small", "#e3e3e6", 70, "right");
      } else if (showWifi) {
        c.save();
        c.strokeStyle = "#e3e3e6";
        c.lineWidth = 1.2;
        c.beginPath(); c.arc(282, 14, 5, Math.PI * 1.2, Math.PI * 1.8); c.stroke();
        c.beginPath(); c.arc(282, 14, 2.8, Math.PI * 1.2, Math.PI * 1.8); c.stroke();
        o(282, 14, 1, 1, "#e3e3e6");
        c.restore();
      }

      // Horizontal Nokia green-segmented battery icon
      b(293, 6, 20, 10, "#1d1e20", 1, "#e6e7ea", 1);
      b(313, 8.5, 2, 5, "#e6e7ea");
      for (let i = 0; i < 4; i++) {
        const col = i < battery ? (battery === 1 ? "#e05248" : "#6ec82c") : "#36383b";
        b(295 + i * 4, 8, 3, 6, col);
      }
    }

    function soft(left, right, clock) {
      const lText = left == null ? "Options" : left;
      const rText = right == null ? "Back" : right;
      const clk = clock == null ? "6:03 pm" : clock;
      b(0, 218, 320, 22, g(218, 22, "#202022e8", "#121214f2"));
      l(0, 218.5, 320, 218.5, "#ffffff2e", 1);
      text(lText, 7, 234, "soft", "#f5f5f7", 104, "left");
      if (clk) {
        text(clk, 160, 233, "time", "#cfd1d6", 88, "center");
      }
      text(rText, 313, 234, "soft", "#f5f5f7", 104, "right");
    }

    function scroll(count, visible, first, top, bottom) {
      const sy = top == null ? 26 : top;
      const ey = bottom == null ? 214 : bottom;
      const h = Math.max(16, ey - sy);
      const len = Math.max(18, Math.round(h * Math.min(1, visible / Math.max(1, count))));
      const travel = Math.max(0, h - len);
      const pos = Math.round(travel * (first || 0) / Math.max(1, count - visible));
      b(312, sy, 5, h, "#2c2c30aa", 2.5);
      b(312, sy + pos, 5, len, light ? "#65616b" : "#dedce3", 2.5);
      l(313, sy + pos + 2, 313, sy + pos + len - 2, "#ffffff99", 1);
    }

    function icon(name, x, y, size) {
      stamp(c, name, x, y, size, 0);
    }

    function popupMenu(items, selectedIdx, x, bottomY, w) {
      const px = x == null ? 4 : x;
      const pw = w == null ? 168 : w;
      const rowH = 22;
      const ph = items.length * rowH + 10;
      const py = (bottomY == null ? 216 : bottomY) - ph;

      // Shadow
      b(px + 2, py + 2, pw, ph, "#00000066", 4);
      // Outer silver/graphite Symbian popup frame
      b(px, py, pw, ph, "#c6bfc7", 4, "#29282b", 1.2);
      b(px + 2, py + 2, pw - 4, ph - 4, g(py + 2, ph - 4, "#fcfbfd", "#ece8ee"), 3, "#8a8590", 0.8);

      items.forEach((item, i) => {
        const label = typeof item === "string" ? item : item.label;
        const sub = typeof item === "object" && item.right ? item.right : null;
        const checked = typeof item === "object" && item.checked;
        const ry = py + 5 + i * rowH;
        const active = i === selectedIdx;
        if (active) {
          card(px + 4, ry, pw - 8, rowH, 3);
        }
        text(label, px + 11, ry + 15, active ? "selected" : "small", "#121216", pw - (sub || checked ? 42 : 20));
        if (checked) {
          p("M" + (px + pw - 20) + " " + (ry + 11) + "l3 3 6 -6", null, "#4e8a16", 1.8);
        } else if (sub) {
          text(sub, px + pw - 11, ry + 15, "small", "#55525a", 30, "right");
        }
        if (i < items.length - 1 && !active && i + 1 !== selectedIdx) {
          dots(px + 8, ry + rowH, px + pw - 8, "#c2bcc6");
        }
      });
    }

    function miniCheck(x, y, checked) {
      b(x, y, 12, 12, "#ffffff", 2, "#6d6a72", 1);
      if (checked) {
        p("M" + (x + 2.5) + " " + (y + 6) + "l2.5 2.5 4.5 -5", null, "#3a7d10", 1.8);
      }
    }

    function unreadDot(x, y, count) {
      if (count != null && count > 0) {
        const txt = String(count);
        const w = Math.max(16, txt.length * 6 + 8);
        b(x - w, y, w, 14, g(y, 14, "#5d96d6", "#2f64a0"), 7, "#1e3e66", 0.8);
        text(txt, x - w / 2, y + 10.5, "small", "#ffffff", w - 4, "center");
      } else {
        o(x, y, 3.2, 3.2, "#497cb0", "#1f3e60", 0.6);
      }
    }

    return {
      canvas: el,
      ctx: c,
      t,
      light,
      theme,
      b, g, o, p, l,
      text,
      textWidth,
      card,
      paper,
      bevelBox,
      inputBox,
      progressBar,
      dots,
      tabs,
      status,
      soft,
      scroll,
      icon,
      popupMenu,
      miniCheck,
      unreadDot,
    };
  }

  function mountAppCard(cfg) {
    document.body.innerHTML = "";
    const wrap = document.createElement("div");
    wrap.className = "e72-card";

    const header = document.createElement("header");
    header.className = "e72-card-header";
    header.innerHTML =
      '<div class="e72-card-title-group">' +
        '<span class="e72-card-badge">' + (cfg.appNumber || "APP") + "</span>" +
        "<div>" +
          '<h1 class="e72-card-title"></h1>' +
          '<p class="e72-card-subtitle"></p>' +
        "</div>" +
      "</div>" +
      '<div class="e72-card-meta">Nokia E72 · Symbian S60v3 FP2 · 320×240 RGB565 (2×)</div>';
    header.querySelector(".e72-card-title").textContent = cfg.appName || "App";
    header.querySelector(".e72-card-subtitle").textContent = cfg.subtitle || "";
    wrap.appendChild(header);

    const grid = document.createElement("div");
    grid.className = "e72-screen-grid";

    (cfg.screens || []).forEach((scr, idx) => {
      const cell = document.createElement("section");
      cell.className = "e72-screen-cell";

      const cap = document.createElement("div");
      cap.className = "e72-screen-caption";
      const lbl = document.createElement("span");
      lbl.className = "e72-screen-label";
      lbl.textContent = (idx + 1) + ". " + (scr.title || ("Screen " + (idx + 1)));
      const tag = document.createElement("span");
      tag.className = "e72-screen-tag";
      tag.textContent = scr.tag || "320×240";
      cap.appendChild(lbl);
      cap.appendChild(tag);

      const frame = document.createElement("div");
      frame.className = "e72-screen-frame";

      const out = canvas(640, 480);
      const octx = out.getContext("2d");
      octx.imageSmoothingEnabled = false;
      const src = scr.canvas || scr;
      octx.drawImage(src, 0, 0, 320, 240, 0, 0, 640, 480);

      frame.appendChild(out);
      cell.appendChild(cap);
      cell.appendChild(frame);
      grid.appendChild(cell);
    });

    wrap.appendChild(grid);

    const footer = document.createElement("footer");
    footer.className = "e72-card-footer";
    const leftF = document.createElement("span");
    leftF.textContent = cfg.footer || "Gearbox6 OS · Designed by Codex gpt-6.3-astra";
    const rightF = document.createElement("span");
    rightF.textContent = "Theme: Zodium Graphite · Zero ActionStrip pills · Native Symbian chrome";
    footer.appendChild(leftF);
    footer.appendChild(rightF);
    wrap.appendChild(footer);

    document.body.appendChild(wrap);
    document.body.dataset.cardReady = "true";
    window.__CARD_SIZE = {
      width: Math.ceil(wrap.getBoundingClientRect().width),
      height: Math.ceil(wrap.getBoundingClientRect().height),
    };
  }

  window.E72Kit = {
    SPEC: S,
    themes: S.themes,
    brushes,
    renderIcon: renderE72Icon,
    stampIcon: stamp,
    renderWallpaper: getWallpaper,
    createScreen,
    mountAppCard,
    canvas,
  };
})();
