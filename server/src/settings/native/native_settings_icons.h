#pragma once

#include <string_view>

// Vector art of the settings window that the design reference draws inline, compiled in so
// the window does not depend on the installed asset folder for it. The icons are Lucide
// (ISC license, https://lucide.dev) as the design reference uses them: 24x24, stroked in
// `currentColor`, which TintSvg replaces with the theme color.
namespace native_settings::icons
{
// Sidebar, <Icon size={16} strokeWidth={1.75}>.
inline constexpr std::string_view kKeyboard =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M10 8h.01"/><path d="M12 12h.01"/><path d="M14 8h.01"/><path d="M16 12h.01"/><path d="M18 8h.01"/><path d="M6 8h.01"/><path d="M7 16h10"/><path d="M8 12h.01"/><rect width="20" height="16" x="2" y="4" rx="2"/></svg>)";
inline constexpr std::string_view kHash =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><line x1="4" x2="20" y1="9" y2="9"/><line x1="4" x2="20" y1="15" y2="15"/><line x1="10" x2="8" y1="3" y2="21"/><line x1="16" x2="14" y1="3" y2="21"/></svg>)";
inline constexpr std::string_view kSparkles =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M11.017 2.814a1 1 0 0 1 1.966 0l1.051 5.558a2 2 0 0 0 1.594 1.594l5.558 1.051a1 1 0 0 1 0 1.966l-5.558 1.051a2 2 0 0 0-1.594 1.594l-1.051 5.558a1 1 0 0 1-1.966 0l-1.051-5.558a2 2 0 0 0-1.594-1.594l-5.558-1.051a1 1 0 0 1 0-1.966l5.558-1.051a2 2 0 0 0 1.594-1.594z"/><path d="M20 2v4"/><path d="M22 4h-4"/><circle cx="4" cy="20" r="2"/></svg>)";
inline constexpr std::string_view kLanguages =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="m5 8 6 6"/><path d="m4 14 6-6 2-3"/><path d="M2 5h12"/><path d="M7 2h1"/><path d="m22 22-5-10-5 10"/><path d="M14 18h6"/></svg>)";
inline constexpr std::string_view kCommand =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M15 6v12a3 3 0 1 0 3-3H6a3 3 0 1 0 3 3V6a3 3 0 1 0-3 3h12a3 3 0 1 0-3-3"/></svg>)";
inline constexpr std::string_view kBookOpen =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M12 5v16"/><path d="M20.001 19A2 2 0 0 0 22 17V5a2 2 0 0 0-1.999-2L16 3.002A5 5 0 0 0 12 5a5 5 0 0 0-4-2H4a2 2 0 0 0-2 2v12a2 2 0 0 0 1.999 2H8a5 5 0 0 1 4 2 5 5 0 0 1 4-2z"/></svg>)";
inline constexpr std::string_view kPalette =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M12 22a1 1 0 0 1 0-20 10 9 0 0 1 10 9 5 5 0 0 1-5 5h-2.25a1.75 1.75 0 0 0-1.4 2.8l.3.4a1.75 1.75 0 0 1-1.4 2.8z"/><circle cx="13.5" cy="6.5" r=".5" fill="currentColor"/><circle cx="17.5" cy="10.5" r=".5" fill="currentColor"/><circle cx="6.5" cy="12.5" r=".5" fill="currentColor"/><circle cx="8.5" cy="7.5" r=".5" fill="currentColor"/></svg>)";
inline constexpr std::string_view kShirt =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M20.38 3.46 16 2a4 4 0 0 1-8 0L3.62 3.46a2 2 0 0 0-1.34 2.23l.58 3.47a1 1 0 0 0 .99.84H6v10c0 1.1.9 2 2 2h8a2 2 0 0 0 2-2V10h2.15a1 1 0 0 0 .99-.84l.58-3.47a2 2 0 0 0-1.34-2.23"/></svg>)";
inline constexpr std::string_view kPanelTop =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect width="18" height="18" x="3" y="3" rx="2"/><path d="M3 9h18"/></svg>)";
inline constexpr std::string_view kMic =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M12 19v3"/><path d="M19 10v2a7 7 0 0 1-14 0v-2"/><rect x="9" y="2" width="6" height="13" rx="3"/></svg>)";
inline constexpr std::string_view kMonitor =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><rect width="20" height="14" x="2" y="3" rx="2"/><line x1="8" x2="16" y1="21" y2="21"/><line x1="12" x2="12" y1="17" y2="21"/></svg>)";
inline constexpr std::string_view kPenLine =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M13 21h8"/><path d="M21.174 6.812a1 1 0 0 0-3.986-3.987L3.842 16.174a2 2 0 0 0-.5.83l-1.321 4.352a.5.5 0 0 0 .623.622l4.353-1.32a2 2 0 0 0 .83-.497z"/></svg>)";
inline constexpr std::string_view kWrench =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M14.7 6.3a1 1 0 0 0 0 1.4l1.6 1.6a1 1 0 0 0 1.4 0l3.106-3.105c.32-.322.863-.22.983.218a6 6 0 0 1-8.259 7.057l-7.91 7.91a1 1 0 0 1-2.999-3l7.91-7.91a6 6 0 0 1 7.057-8.259c.438.12.54.662.219.984z"/></svg>)";
inline constexpr std::string_view kChartColumn =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M3 3v16a2 2 0 0 0 2 2h16"/><path d="M18 17V9"/><path d="M13 17V5"/><path d="M8 17v-3"/></svg>)";
inline constexpr std::string_view kRefreshCw =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M3 12a9 9 0 0 1 9-9 9.75 9.75 0 0 1 6.74 2.74L21 8"/><path d="M21 3v5h-5"/><path d="M21 12a9 9 0 0 1-9 9 9.75 9.75 0 0 1-6.74-2.74L3 16"/><path d="M8 16H3v5"/></svg>)";
inline constexpr std::string_view kLifeBuoy =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><path d="m4.93 4.93 4.24 4.24"/><path d="m14.83 9.17 4.24-4.24"/><path d="m14.83 14.83 4.24 4.24"/><path d="m9.17 14.83-4.24 4.24"/><circle cx="12" cy="12" r="4"/></svg>)";
inline constexpr std::string_view kInfo =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><path d="M12 16v-4"/><path d="M12 8h.01"/></svg>)";
inline constexpr std::string_view kMessageSquare =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M22 17a2 2 0 0 1-2 2H6.828a2 2 0 0 0-1.414.586l-2.202 2.202A.71.71 0 0 1 2 21.286V5a2 2 0 0 1 2-2h16a2 2 0 0 1 2 2z"/></svg>)";
inline constexpr std::string_view kSettings2 =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.75" stroke-linecap="round" stroke-linejoin="round"><path d="M14 17H5"/><path d="M19 7h-9"/><circle cx="17" cy="17" r="3"/><circle cx="7" cy="7" r="3"/></svg>)";

// The sidebar search box, <Icon size={13} strokeWidth={1.5}>.
inline constexpr std::string_view kSearch =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round"><path d="m21 21-4.34-4.34"/><circle cx="11" cy="11" r="8"/></svg>)";
// Expander chevron (strokeWidth 2).
inline constexpr std::string_view kChevronRight =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m9 18 6-6-6-6"/></svg>)";
// The NumberField's increase button.
inline constexpr std::string_view kChevronUp =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m18 15-6-6-6 6"/></svg>)";
// Icon buttons in a TextField's end slot: the model list and the password reveal.
inline constexpr std::string_view kChevronDown =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="m6 9 6 6 6-6"/></svg>)";
inline constexpr std::string_view kEye =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M2.062 12.348a1 1 0 0 1 0-.696 10.75 10.75 0 0 1 19.876 0 1 1 0 0 1 0 .696 10.75 10.75 0 0 1-19.876 0"/><circle cx="12" cy="12" r="3"/></svg>)";
inline constexpr std::string_view kEyeOff =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><path d="M10.733 5.076a10.744 10.744 0 0 1 11.205 6.575 1 1 0 0 1 0 .696 10.8 10.8 0 0 1-1.444 2.49"/><path d="M14.084 14.158a3 3 0 0 1-4.242-4.242"/><path d="M17.479 17.499a10.75 10.75 0 0 1-15.417-5.151 1 1 0 0 1 0-.696 10.75 10.75 0 0 1 4.446-5.143"/><path d="m2 2 20 20"/></svg>)";
// Reshaped's check mark (Checkbox) and Select arrows.
inline constexpr std::string_view kCheck =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" stroke="currentColor" fill="none" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"><polyline points="20 6 9 17 4 12"/></svg>)";
inline constexpr std::string_view kSelectArrows =
    R"(<svg viewBox="0 0 24 24" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M7 16L12 21L17 16" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/><path d="M17 8L12 3L7 8" stroke="currentColor" stroke-width="2" stroke-linecap="round" stroke-linejoin="round"/></svg>)";

// The help / about / feedback pages, the design's `docIcon` (strokeWidth 1.8).
namespace doc
{
inline constexpr std::string_view kArrowUpRight =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M7 17 17 7"/><path d="M7 7h10v10"/></svg>)";
inline constexpr std::string_view kBookText =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 19.5v-15A2.5 2.5 0 0 1 6.5 2H19a1 1 0 0 1 1 1v18a1 1 0 0 1-1 1H6.5a1 1 0 0 1 0-5H20"/><path d="M8 7h6"/><path d="M8 11h8"/></svg>)";
inline constexpr std::string_view kCircleHelp =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><path d="M9.09 9a3 3 0 0 1 5.83 1c0 2-3 3-3 3"/><path d="M12 17h.01"/></svg>)";
inline constexpr std::string_view kGlobe =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><path d="M12 2a14.5 14.5 0 0 0 0 20 14.5 14.5 0 0 0 0-20"/><path d="M2 12h20"/></svg>)";
inline constexpr std::string_view kFileText =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M15 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7Z"/><path d="M14 2v4a2 2 0 0 0 2 2h4"/><path d="M10 9H8"/><path d="M16 13H8"/><path d="M16 17H8"/></svg>)";
inline constexpr std::string_view kShieldCheck =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M20 13c0 5-3.5 7.5-7.66 8.95a1 1 0 0 1-.67-.01C7.5 20.5 4 18 4 13V6a1 1 0 0 1 1-1c2 0 4.5-1.2 6.24-2.72a1.170 1.170 0 0 1 1.52 0C14.51 3.810 17 5 19 5a1 1 0 0 1 1 1z"/><path d="m9 12 2 2 4-4"/></svg>)";
inline constexpr std::string_view kInfo =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><circle cx="12" cy="12" r="10"/><path d="M12 16v-4"/><path d="M12 8h.01"/></svg>)";
inline constexpr std::string_view kKeyboard =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><rect width="20" height="16" x="2" y="4" rx="2"/><path d="M6 8h.01"/><path d="M10 8h.01"/><path d="M14 8h.01"/><path d="M18 8h.01"/><path d="M8 12h.01"/><path d="M12 12h.01"/><path d="M16 12h.01"/><path d="M7 16h10"/></svg>)";
inline constexpr std::string_view kHash =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="M4 9h16"/><path d="M4 15h16"/><path d="M10 3 8 21"/><path d="M16 3l-2 18"/></svg>)";
inline constexpr std::string_view kSparkles =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.8" stroke-linecap="round" stroke-linejoin="round"><path d="m12 3-1.9 5.8a2 2 0 0 1-1.3 1.3L3 12l5.8 1.9a2 2 0 0 1 1.3 1.3L12 21l1.9-5.8a2 2 0 0 1 1.3-1.3L21 12l-5.8-1.9a2 2 0 0 1-1.3-1.3Z"/><path d="M5 3v4"/><path d="M19 17v4"/><path d="M3 5h4"/><path d="M17 19h4"/></svg>)";
// Brand marks: GitHub is filled in `currentColor`; Telegram (a blue disc with a white plane, so the
// plane stays white on a dark tile) and QQ keep their own colors.
inline constexpr std::string_view kGitHub =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="currentColor"><path d="M12 .297c-6.63 0-12 5.373-12 12 0 5.303 3.438 9.8 8.205 11.385.6.113.82-.258.82-.577 0-.285-.01-1.04-.015-2.04-3.338.724-4.042-1.61-4.042-1.61C4.422 18.070 3.633 17.700 3.633 17.700c-1.087-.744.084-.729.084-.729 1.205.084 1.838 1.236 1.838 1.236 1.070 1.835 2.809 1.305 3.495.998.108-.776.417-1.305.76-1.605-2.665-.3-5.466-1.332-5.466-5.930 0-1.310.465-2.380 1.235-3.220-.135-.303-.54-1.523.105-3.176 0 0 1.005-.322 3.300 1.230.96-.267 1.980-.399 3-.405 1.020.006 2.040.138 3 .405 2.280-1.552 3.285-1.230 3.285-1.230.645 1.653.24 2.873.12 3.176.765.84 1.230 1.910 1.230 3.220 0 4.610-2.805 5.625-5.475 5.920.42.36.81 1.096.81 2.220 0 1.606-.015 2.896-.015 3.286 0 .315.21.69.825.57C20.565 22.092 24 17.592 24 12.297c0-6.627-5.373-12-12-12"/></svg>)";
inline constexpr std::string_view kTelegram =
    R"(<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24"><circle cx="12" cy="12" r="12" fill="#229ed9"/><path fill="#ffffff" d="M16.906 7.224c.1-.002.321.023.465.14a.506.506 0 0 1 .171.325c.016.093.036.306.02.472-.18 1.898-.962 6.502-1.36 8.627-.168.9-.499 1.201-.82 1.230-.696.065-1.225-.46-1.900-.902-1.056-.693-1.653-1.124-2.678-1.800-1.185-.78-.417-1.210.258-1.910.177-.184 3.247-2.977 3.307-3.230.007-.032.014-.15-.056-.212s-.174-.041-.249-.024c-.106.024-1.793 1.140-5.061 3.345-.48.33-.913.49-1.302.48-.428-.008-1.252-.241-1.865-.44-.752-.245-1.349-.374-1.297-.789.027-.216.325-.437.893-.663 3.498-1.524 5.830-2.529 6.998-3.014 3.332-1.386 4.025-1.627 4.476-1.635z"/></svg>)";
// 121 x 144: drawn 27px tall in a 42px tile.
inline constexpr float kQqAspect = 120.99969f / 143.88988f;
inline constexpr std::string_view kQq =
    R"svg(<svg viewBox="0 0 120.99969 143.88988" xmlns="http://www.w3.org/2000/svg"><g transform="matrix(.35277779 0 0 .35277779 -44.0002378 -32.999882)"><path d="m296.23047 496.73437c-35.52735 0-68.14063-11.89062-89.13672-29.65234-10.66406 3.1875-24.30469 8.3125-32.91016 14.67188-7.36718 5.4375-6.44922 10.98046-5.12109 13.21875 5.82812 9.83593 99.98437 6.28125 127.16797 3.21875zm0 0" fill="#faab07"/><path d="m296.23047 496.73437c35.53125 0 68.14062-11.89062 89.14062-29.65234 10.66016 3.1875 24.30078 8.3125 32.91016 14.67188 7.36328 5.4375 6.44531 10.98046 5.11719 13.21875-5.82813 9.83593-99.98438 6.28125-127.16797 3.21875zm0 0" fill="#faab07"/><path d="m296.4375 283.80078c58.67187-.39844 105.69141-11.75391 121.625-16.10937 3.79687-1.03907 5.82812-2.90235 5.82812-2.90235.0156-.53515.24219-9.55078.24219-14.20312 0-78.32813-36.97656-157.039065-127.91406-157.042971-90.93359.0039-127.91016 78.714841-127.91016 157.042971 0 4.65234.22657 13.66797.24219 14.20312 0 0 1.65234 1.74219 4.67969 2.58594 14.71094 4.09375 62.61719 16.01562 122.77344 16.42578zm0 0"/><path d="m455.87109 349.05469c-3.63672-11.70313-8.60156-25.35157-13.6289-38.46094 0 0-2.89063-.35547-4.35547.0664-45.10938 13.10546-99.78516 21.45703-141.44922 20.95312h-.43359c-41.4336.49609-95.73829-7.75781-140.69532-20.73437-1.71875-.4961-5.10937-.28516-5.10937-.28516-5.02735 13.10937-9.99219 26.75781-13.62891 38.46094-17.34375 55.8125-11.72265 78.91015-7.44531 79.42968 9.17969 1.10938 35.73437-42.01562 35.73437-42.01562 0 43.82031 39.5625 111.10547 130.16016 111.72266.40234-.004 2-.004 2.40234 0 90.59766-.61719 130.16016-67.90235 130.16016-111.72266 0 0 26.55469 43.125 35.73438 42.01562 4.27734-.51953 9.89843-23.61718-7.44532-79.42968"/><path d="m263.86328 209.26562c-12.33594.5586-22.875-13.49609-23.53906-31.35937-.66797-17.875 8.78125-32.81641 21.11719-33.375 12.32421-.55078 22.85937 13.49609 23.52734 31.36719.67578 17.875-8.77734 32.8164-21.10547 33.36718" fill="#fff"/><path d="m352.11328 177.90625c-.66016 17.86328-11.19922 31.91797-23.53516 31.35937-12.32812-.55468-21.78125-15.49218-21.10546-33.36718.66796-17.8711 11.20312-31.91797 23.52734-31.36719 12.33594.55859 21.78516 15.5 21.11328 33.375" fill="#fff"/><path d="m374.03906 234.49609c-3.29687-7.30078-36.49609-15.4375-77.59765-15.4375h-.44141c-41.10156 0-74.30078 8.13672-77.59766 15.4375-.14843.31641-.24218.66797-.24218 1.03907 0 .52734.17968 1 .45312 1.40625 2.78125 4.04687 39.64453 24.05859 77.38672 24.05859h.44141c37.74218 0 74.60546-20.00781 77.38281-24.05859.27734-.40235.45312-.88282.45312-1.41016 0-.37109-.0898-.71875-.23828-1.03516" fill="#faab07"/><path d="m279.02734 178.16797c.5625 7.05859-3.30859 13.32812-8.63672 14.01172-5.33593.6875-10.11328-4.47657-10.67968-11.53907-.5586-7.0625 3.30859-13.33203 8.625-14.01171 5.34765-.69141 10.13281 4.48046 10.6914 11.53906"/><path d="m312.91797 180.52734c1.08984-1.95312 8.51562-12.22265 23.88672-8.48437 4.03906.98437 5.90625 2.42969 6.30078 2.99609.58203.83985.74219 2.03516.15234 3.64453-1.16797 3.19141-3.58203 3.10547-4.91797 2.48047-.86328-.40234-11.57031-7.53906-21.43359 3.10938-.67969.73047-1.89453.98047-3.04297.11328-1.15234-.8711-1.625-2.63281-.94531-3.85938"/><path d="m296.4375 329.04297h-.43359c-28.33594.34375-62.69141-3.41016-95.96485-9.96875-2.84765 16.49219-4.5664 37.22265-3.08984 61.94531 3.73047 62.48438 40.83984 101.76172 98.11719 102.33203h2.32812c57.28125-.57031 94.38672-39.84765 98.12109-102.33203 1.47657-24.72656-.24609-45.45312-3.09375-61.94922-33.27734 6.5625-67.64062 10.31641-95.98437 9.97266" fill="#fff"/><path d="m215.72266 323.81641v61.49218s28.16796 5.67969 56.39062 1.7461v-56.71875c-17.87891-1.01172-37.16016-3.26563-56.39062-6.51953" fill="#eb1923"/><path d="m423.89062 264.78906s-54.79296 17.29688-127.45312 17.78906h-.43359c-72.54297-.48828-127.26563-17.73046-127.45313-17.78906l-18.35156 45.80469c45.90234 13.83984 102.78906 22.75781 145.80469 22.23828h.43359c43.01562.51953 99.89844-8.39844 145.80469-22.23828zm0 0" fill="#eb1923"/></g></svg>)svg";
} // namespace doc

// The default product logo ("水杉（默认）"), the same drawing as assets/settings/msime.svg.
inline constexpr std::string_view kLogo =
    R"(<svg width="1422" height="1422" viewBox="0 0 1422 1422" fill="none" xmlns="http://www.w3.org/2000/svg"><path d="M311 350.016C311 327.072 326.615 307.096 348.873 301.532L1048.87 126.532C1080.43 118.642 1111 142.51 1111 175.039V1071.96C1111 1094.9 1095.39 1114.9 1073.13 1120.47L373.127 1295.47C341.569 1303.36 311 1279.52 311 1247C311 1147.06 311 950.922 311 811C311 658.224 311 438.431 311 350.016Z" fill="#D4F2E7"/><path d="M428 371L1028.75 200.393V541.607L428 371Z" fill="#A1C353"/><path d="M428 831L1028.75 660.393V1001.61L428 831Z" fill="#C02903" fill-opacity="0.8"/><path d="M983 604L382.25 774.607L382.25 433.393L983 604Z" fill="#00A23A"/><path d="M983 1062L382.25 1232.61L382.25 891.393L983 1062Z" fill="#747C5B" fill-opacity="0.5"/></svg>)";
} // namespace native_settings::icons
