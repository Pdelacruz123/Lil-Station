// Lil Station: arranque, ventana principal y teclas globales.
//
// La ventana solo muestra y manda órdenes. El audio lo maneja Player (player.cpp); las descargas
// y la transcripción, dos instancias de Jobs (jobs.cpp). Cada uno tiene su hilo y sus avisos
// vuelven como WM_PLAYER, WM_DOWNLOAD y WM_TRANSCRIBE.
//
// Aspecto (dudas-interfaz-respuestas.txt): sin barra de menú. La cabecera "ahora suena", el
// transporte, la franja de descarga, las pestañas, los botones de la Biblioteca y la barra de
// estado se dibujan a mano en WM_PAINT, con doble buffer, y responden al mouse por zonas
// (g.hot). La transcripción es TranscriptView (transcript.cpp), la lista de la Biblioteca es
// LibraryView (libraryview.cpp) y los menús son ShowPopup (popup.cpp). El único control de
// Windows que queda es el campo del link.
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <dwmapi.h>
#include <mfapi.h>
#include <psapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <wincodec.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string>
#include <vector>

#include "about.h"
#include "appearance.h"
#include "config.h"
#include "jobs.h"
#include "library.h"
#include "libraryview.h"
#include "player.h"
#include "popup.h"
#include "theme.h"
#include "transcript.h"

namespace {

const wchar_t kClass[] = L"LilStationMain";
const wchar_t kAppName[] = L"Lil Station";
constexpr int kIconId = 1;                  // res/app.rc
constexpr UINT WM_PLAYER = WM_APP + 1;      // avisos del reproductor (wParam = PlayerEvent)
constexpr UINT WM_DOWNLOAD = WM_APP + 2;    // avisos de g.dl (wParam = JobEvent)
constexpr UINT WM_TRANSCRIBE = WM_APP + 3;  // avisos de g.tr (wParam = JobEvent)
constexpr UINT_PTR kTimer = 1;              // refresca posición y RAM; solo corre mientras suena
constexpr UINT_PTR kStripTimer = 2;         // cuenta los segundos de búsqueda; solo mientras se baja algo
constexpr int kSpeedCount = int(std::size(kSpeeds));

enum : int { IdUrl = 100, IdView, IdLib };

// Zonas dibujadas que responden al mouse. Las que siguen a HotTabTranscript no existen en modo mini.
enum Hot { HotNone, HotFold, HotPrev, HotBack, HotPlay, HotFwd, HotNext, HotSeek, HotSpeed,
           HotTabTranscript, HotTabLibrary, HotCancel, HotUrl, HotAdd, HotImport, HotFollow, HotMenu, HotExit,
           HotCount };
enum Tab { TabTranscript, TabLibrary };
const wchar_t* const kTabNames[] = {L"Transcripción", L"Biblioteca"};

// Medidas a 96 DPI (como la galería): alto de la cabecera, del transporte, de la franja de
// descarga, de las pestañas y de la barra de estado. La ventana contraída (modo mini) muestra
// solo las dos primeras.
constexpr int kHeaderH = 116, kCtrlH = 46, kStripH = 56, kTabsH = 35, kStatusH = 28, kMinContentH = 120;
constexpr int kLibBarH = 30;  // fila del link en la Biblioteca

// Glifos de Segoe MDL2 Assets (comprobados dibujándolos). Si la fuente no está, texto.
constexpr wchar_t kGlyphPlay = 0xE768, kGlyphPause = 0xE769, kGlyphPrev = 0xE892, kGlyphNext = 0xE893,
                  kGlyphUp = 0xE70E, kGlyphDown = 0xE70D, kGlyphPower = 0xE7E8, kGlyphSettings = 0xE713,
                  kGlyphHeadphones = 0xE7F6;  // la cabecera, si el audio no tiene miniatura

struct Fonts {
    HFONT ui = nullptr;         // Segoe UI 9 (interfaz)
    HFONT uiSemi = nullptr;     // pestaña activa, título de la descarga
    HFONT meta = nullptr;       // metadatos, barra de estado, tiempos de la transcripción
    HFONT metaSemi = nullptr;  // tiempo de la línea actual
    HFONT title = nullptr;      // título y tiempo de la cabecera
    HFONT phrase = nullptr;     // frase que se está diciendo
    HFONT glyph = nullptr;      // íconos del transporte
    HFONT glyphSmall = nullptr; // chevron, ajustes y apagado
    HFONT glyphBig = nullptr;   // auriculares de la cabecera (sin miniatura)
    HFONT jump = nullptr;       // número dentro del ícono de "10 s"
    HFONT text = nullptr;       // transcripción (según el estilo)
};

struct App {
    HWND wnd = nullptr, url = nullptr;
    int dpi = 96;
    Config cfg;
    Player player;
    Jobs dl;  // descargas: herramientas, links y el modelo
    Jobs tr;  // transcripción (aparte, para que una no espere a la otra)
    bool autoplayNext = false;  // el próximo audio que termine de bajar empieza a sonar
    bool dlCancelled = false;
    std::wstring waitingModel;  // audio a transcribir apenas termine de bajar el modelo
    std::wstring pausing;       // audio cuya transcripción se pausó (se anota al quedar libre)
    std::vector<LibraryItem> items;  // misma posición que las filas de g.lib
    std::wstring current;            // audio abierto; vacío = ninguno
    bool playerStopped = true;       // el hilo de audio terminó bien al cerrar

    // Interfaz dibujada.
    Theme theme{};
    Fonts f;
    HBRUSH bgBrush = nullptr;   // fondo del campo del link (WM_CTLCOLOREDIT)
    HBITMAP thumb = nullptr;    // miniatura del audio que suena, ya recortada y escalada
    std::wstring thumbFor;      // audio de esa miniatura ("" = ninguno)
    int thumbDpi = 0;
    bool mdl2 = false;          // Segoe MDL2 Assets disponible
    TranscriptView view;
    LibraryView lib;
    std::wstring shown;         // audio cuya transcripción se muestra (el que suena, o el elegido)
    RECT hot[HotCount] = {};
    RECT rcThumb{}, rcTime{}, rcTitle{}, rcMeta{}, rcPhrase{}, rcCtrl{}, rcDur{}, rcStrip{}, rcTabs{}, rcContent{},
        rcStatus{}, rcStatusText{}, rcRam{};
    int hover = HotNone, pressed = HotNone;
    bool tracking = false;
    bool dragging = false;  // se está arrastrando la barra de tiempo
    double dragPos = 0, pos = 0;
    int tab = TabTranscript;
    bool collapsed = false;
    int expandedH = 0;      // alto de la ventana antes de contraerla
    bool follow = true;     // "Seguir audio"
    bool strip = false;     // franja de descarga visible (g.dl tiene trabajo)
    bool urlFocus = false;  // el campo del link tiene el foco (borde en acento)
    std::wstring statusText, ramText;
};
App g;

// Medidas a 96 DPI escaladas al DPI del monitor de la ventana.
int S(int v) { return MulDiv(v, g.dpi, 96); }

bool SamePath(const std::wstring& a, const std::wstring& b) {
    return CompareStringOrdinal(a.c_str(), -1, b.c_str(), -1, TRUE) == CSTR_EQUAL;
}

void Redraw(const RECT& r) { InvalidateRect(g.wnd, &r, FALSE); }

void SetStatus(const std::wstring& text) {
    g.statusText = text;
    Redraw(g.rcStatusText);
}

// RAM: el "private working set" es lo que se mide en los objetivos (Claude.md). Ese dato
// (PROCESS_MEMORY_COUNTERS_EX2) solo existe en Windows recientes; si no está, se muestra la
// memoria privada comprometida, que es parecida.
void UpdateRam() {
    PROCESS_MEMORY_COUNTERS_EX2 pmc{};
    SIZE_T bytes = 0;
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
        bytes = pmc.PrivateWorkingSetSize;
    if (!bytes) {
        PROCESS_MEMORY_COUNTERS_EX ex{};
        if (K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&ex), sizeof(ex)))
            bytes = ex.PrivateUsage;
    }
    wchar_t buf[32];
    swprintf_s(buf, L"RAM %.1f MB", bytes / (1024.0 * 1024.0));
    g.ramText = buf;
    Redraw(g.rcRam);
}

std::wstring SpeedText(int i) {
    wchar_t buf[16];
    swprintf_s(buf, L"%.1f×", kSpeeds[i]);
    return buf;
}

int SpeedIndex() {
    for (int i = 0; i < kSpeedCount; ++i)
        if (kSpeeds[i] == g.cfg.speed) return i;
    return 1;  // 1.0x
}

void ApplySpeed(int i) {
    i = std::clamp(i, 0, kSpeedCount - 1);
    g.cfg.speed = kSpeeds[i];
    g.player.SetSpeed(kSpeeds[i]);
    Redraw(g.hot[HotSpeed]);
}

// "AAAA-MM-DD" de hoy (hora local), para el chequeo diario de yt-dlp.
std::wstring Today() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t buf[16];
    swprintf_s(buf, L"%04u-%02u-%02u", st.wYear, st.wMonth, st.wDay);
    return buf;
}

// Rectángulo de una zona en coordenadas de pantalla (para ubicar los menús).
RECT ScreenRect(const RECT& r) {
    RECT s = r;
    MapWindowPoints(g.wnd, nullptr, reinterpret_cast<POINT*>(&s), 2);
    return s;
}

// ------------------------------------------------------------------ biblioteca
int SelectedIndex() {
    const int i = g.lib.Selected();
    return i < int(g.items.size()) ? i : -1;  // la fila de la descarga en curso no es un elemento
}

std::wstring SelectedPath() {
    const int i = SelectedIndex();
    return i >= 0 ? g.items[size_t(i)].path : L"";
}

int IndexOf(const std::wstring& path) {
    for (size_t i = 0; i < g.items.size(); ++i)
        if (SamePath(g.items[i].path, path)) return int(i);
    return -1;
}

// Estado que se ve en la lista: lo que está pasando ahora (transcribiendo, en cola) manda sobre
// lo guardado en la ficha.
std::wstring StateText(const LibraryItem& it) {
    if (SamePath(it.path, g.tr.CurrentItem())) {
        const JobProgress p = g.tr.Progress();
        return p.fraction >= 0 ? L"Transcribiendo " + std::to_wstring(int(p.fraction * 100)) + L" %"
                               : L"Transcribiendo…";
    }
    if (g.tr.Queued(it.path)) return L"En cola";
    return it.state;
}

// Arma las filas de la lista. Lo que se está bajando va al final, como fila apagada.
void UpdateRows() {
    std::vector<LibraryRow> rows;
    rows.reserve(g.items.size() + 1);
    for (const LibraryItem& it : g.items)
        rows.push_back({it.title, it.duration > 0 ? FormatTime(it.duration) : L"", it.lang, StateText(it),
                        SamePath(it.path, g.current), false});
    const JobProgress p = g.dl.Progress();
    if (p.link)
        rows.push_back({p.title, L"", L"",
                        p.fraction >= 0 ? L"Bajando " + std::to_wstring(int(p.fraction * 100)) + L" %" : L"Buscando…",
                        false, true});
    g.lib.SetRows(std::move(rows));
}

// ------------------------------------------------------------------ transcripción (vista)
// Muestra la transcripción del audio que suena; si no suena nada, la del elegido en la
// biblioteca. reload: volver a leer el archivo aunque sea el mismo audio (se está transcribiendo).
void UpdateShown(bool reload = false) {
    const std::wstring path = g.current.empty() ? SelectedPath() : g.current;
    const bool same = SamePath(path, g.shown);
    if (same && !reload) return;
    g.shown = path;
    const int i = IndexOf(path);
    const std::wstring sub = i >= 0 ? SubtitlePath(path, g.items[size_t(i)].lang) : L"";
    g.view.SetCues(sub.empty() ? std::vector<Cue>{} : LoadSrt(sub), same);
    g.view.SetEmptyText(path.empty() ? L"Elige un audio en la Biblioteca."
                        : SamePath(g.tr.CurrentItem(), path)
                            ? L"Transcribiendo... las líneas aparecen aquí a medida que salen."
                            : L"Este audio todavía no tiene transcripción.\n"
                              L"Se crea en la Biblioteca: clic derecho sobre el audio > Transcribir.");
    g.view.SetTime(SamePath(path, g.current) ? g.pos : -1);
    Redraw(g.rcPhrase);
}

// ------------------------------------------------------------------ posición
void ShowPosition(double t) {
    g.pos = t;
    if (!g.current.empty() && SamePath(g.shown, g.current)) g.view.SetTime(t);
    Redraw(g.rcTime);
    Redraw(g.rcPhrase);
    Redraw(g.rcCtrl);
}

void ResetPositionUi() {
    KillTimer(g.wnd, kTimer);
    g.pos = 0;
    InvalidateRect(g.wnd, nullptr, FALSE);
    UpdateRows();
    UpdateShown();
}

// Los saltos se calculan acá y se mandan como posición absoluta: así la interfaz muestra el
// destino al instante, aunque esté en pausa (el timer no corre en pausa).
void SeekBy(double delta) {
    if (g.current.empty()) return;
    const double t = std::clamp(g.player.Position() + delta, 0.0, g.player.Duration());
    g.player.SeekTo(t);
    ShowPosition(t);
}

// Vuelve a leer la carpeta. Mantiene seleccionado lo que estaba (o lo que suena).
void Refresh() {
    const std::wstring keep = SelectedIndex() >= 0 ? SelectedPath() : g.current;
    g.items = ScanLibrary(g.cfg.library);
    UpdateRows();
    g.lib.Select(IndexOf(keep));
    UpdateShown();
    Redraw(g.rcTitle);
    Redraw(g.rcMeta);
}

void PlayIndex(int i) {
    if (i < 0 || i >= int(g.items.size())) return;
    g.current = g.items[size_t(i)].path;
    g.pos = 0;
    g.player.Open(g.current);
    g.follow = true;  // otro audio: vuelve a seguirlo aunque se hubiera apagado
    g.view.SetFollow(true);
    UpdateRows();
    g.lib.Select(i);
    SetStatus(L"");
    UpdateShown();
    InvalidateRect(g.wnd, nullptr, FALSE);
}

void PlaySelected() { PlayIndex(std::max(0, SelectedIndex())); }

void DoAction(Action a) {
    switch (a) {
        case ActPlayPause:
            if (g.current.empty())
                PlaySelected();
            else
                g.player.TogglePause();
            break;
        case ActBackShort: SeekBy(-g.cfg.shortJump); break;
        case ActFwdShort: SeekBy(g.cfg.shortJump); break;
        case ActBackLong: SeekBy(-g.cfg.longJump); break;
        case ActFwdLong: SeekBy(g.cfg.longJump); break;
        case ActSpeedDown: ApplySpeed(SpeedIndex() - 1); break;
        case ActSpeedUp: ApplySpeed(SpeedIndex() + 1); break;
        case ActPrev: PlayIndex(IndexOf(g.current) - 1); break;
        case ActNext: PlayIndex(IndexOf(g.current) + 1); break;
        default: break;
    }
}

// Importar copia o mueve el archivo a la carpeta de la biblioteca (se pregunta cuál).
// shortcut: copia en el hilo de la interfaz (se congela unos segundos con archivos de cientos de MB); pasar a un hilo si molesta.
void ImportFile() {
    wchar_t file[32768] = L"";
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g.wnd;
    ofn.lpstrFilter = L"Audio (*.m4a; *.mp4; *.mp3; *.wav)\0*.m4a;*.mp4;*.mp3;*.wav\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = DWORD(std::size(file));
    ofn.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    if (!GetOpenFileNameW(&ofn)) return;

    const std::wstring src = file;
    if (!IsSupportedAudio(src)) {
        MessageBoxW(g.wnd, L"Solo se aceptan archivos .m4a, .mp4, .mp3 y .wav.", kAppName, MB_ICONWARNING);
        return;
    }
    const std::wstring dst = g.cfg.library + L"\\" + src.substr(src.find_last_of(L"\\/") + 1);
    if (!SamePath(src, dst)) {
        const int r = MessageBoxW(g.wnd,
                                  L"¿Copiar el archivo a la biblioteca?\n\n"
                                  L"Sí: copiar (el original queda donde está).\n"
                                  L"No: mover (el original se quita de su carpeta).",
                                  kAppName, MB_YESNOCANCEL | MB_ICONQUESTION);
        if (r == IDCANCEL) return;
        // Nunca se reemplaza un archivo que ya está en la biblioteca.
        const BOOL ok = r == IDYES ? CopyFileW(src.c_str(), dst.c_str(), TRUE)
                                   : MoveFileExW(src.c_str(), dst.c_str(), MOVEFILE_COPY_ALLOWED);
        if (!ok) {
            const DWORD e = GetLastError();
            MessageBoxW(g.wnd,
                        e == ERROR_FILE_EXISTS || e == ERROR_ALREADY_EXISTS
                            ? L"Ya hay un archivo con ese nombre en la biblioteca."
                            : L"No se pudo copiar o mover el archivo.",
                        kAppName, MB_ICONWARNING);
            return;
        }
    }
    Refresh();
    g.lib.Select(IndexOf(dst));
    UpdateShown();
}

// Manda a la Papelera el audio y sus archivos (ficha y subtítulos), después de confirmar.
void DeleteSelected() {
    const int i = SelectedIndex();
    if (i < 0) return;
    const LibraryItem it = g.items[size_t(i)];
    const std::wstring ask = L"¿Mandar a la Papelera \"" + it.title + L"\" y sus subtítulos?";
    if (MessageBoxW(g.wnd, ask.c_str(), kAppName, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return;
    if (SamePath(it.path, g.current)) {
        g.player.Close();  // espera a que el archivo quede libre
        g.current.clear();
        ResetPositionUi();
    }
    if (SamePath(it.path, g.tr.CurrentItem())) {
        // El transcriptor tiene abiertos el audio y el .srt.part: se lo termina y se espera
        // (como mucho ~2 s) a que los suelte. Sin anotar la pausa: la ficha se va a borrar.
        g.tr.Cancel();
        for (int k = 0; k < 40 && !g.tr.CurrentItem().empty(); ++k) Sleep(50);
    }
    if (SamePath(it.path, g.pausing)) g.pausing.clear();
    std::wstring from;  // lista de rutas separadas por \0 y terminada en \0\0
    for (const std::wstring& f : ItemFiles(it.path)) from += f + L'\0';
    from += L'\0';
    SHFILEOPSTRUCTW op{};
    op.hwnd = g.wnd;
    op.wFunc = FO_DELETE;
    op.pFrom = from.c_str();
    op.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION;  // ALLOWUNDO = a la Papelera
    SHFileOperationW(&op);
    Refresh();
}

void ShowInFolder() {
    const int i = SelectedIndex();
    if (i < 0) return;
    PIDLIST_ABSOLUTE pidl = nullptr;
    if (SUCCEEDED(SHParseDisplayName(g.items[size_t(i)].path.c_str(), nullptr, &pidl, 0, nullptr))) {
        SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);  // con 0 elementos, selecciona el de pidl
        CoTaskMemFree(pidl);
    }
}

void ChooseFolder() {
    BROWSEINFOW bi{};
    bi.hwndOwner = g.wnd;
    bi.lpszTitle = L"Elige la carpeta de la biblioteca:";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;  // NEWDIALOGSTYLE necesita COM STA
    PIDLIST_ABSOLUTE pidl = SHBrowseForFolderW(&bi);
    if (!pidl) return;
    wchar_t path[MAX_PATH];
    const BOOL ok = SHGetPathFromIDListW(pidl, path);
    CoTaskMemFree(pidl);
    if (!ok) return;  // carpeta virtual (p. ej. "Este equipo")
    g.cfg.library = path;
    SaveConfig(g.cfg);
    Refresh();
}

void About() {
    std::vector<std::pair<std::wstring, std::wstring>> keys;
    for (int a = 0; a < ActCount; ++a)
        if (g.cfg.keys[a].vk) keys.emplace_back(ActionName(Action(a), g.cfg), HotkeyToText(g.cfg.keys[a]));
    ShowAbout(g.wnd, g.theme, g.dpi, keys);
}

// ------------------------------------------------------------------ descargas
// La franja de descarga se ve mientras g.dl tiene trabajo (en las dos pestañas).
void Layout();
void UpdateStrip() {
    const bool on = g.dl.Busy();
    if (on != g.strip) {
        g.strip = on;
        if (on)
            SetTimer(g.wnd, kStripTimer, 1000, nullptr);
        else
            KillTimer(g.wnd, kStripTimer);
        Layout();
        InvalidateRect(g.wnd, nullptr, FALSE);
    }
    Redraw(g.rcStrip);
}

// yt-dlp y Deno no vienen con la app: la primera vez se pide permiso para bajarlos.
bool EnsureTools() {
    if (Jobs::ToolsReady()) return true;
    const int r = MessageBoxW(g.wnd,
                              L"Para bajar audio, Lil Station necesita dos programas gratuitos que no vienen incluidos:\n\n"
                              L"  - yt-dlp (~23 MB), que baja el audio.\n"
                              L"  - Deno (~42 MB de descarga, ~97 MB instalado), que yt-dlp usa con YouTube.\n"
                              L"    Si ya tienes Deno instalado, no se baja.\n\n"
                              L"Se bajan de sus páginas oficiales en github.com, se comprueba que no estén alterados "
                              L"y se guardan en %LOCALAPPDATA%\\Lil Station\\bin.\n\n¿Bajarlos ahora?",
                              kAppName, MB_YESNO | MB_ICONQUESTION);
    if (r != IDYES) return false;
    g.dl.InstallTools();
    return true;
}

void AddLink() {
    const int len = GetWindowTextLengthW(g.url);
    std::wstring url(size_t(len) + 1, L'\0');
    GetWindowTextW(g.url, url.data(), len + 1);
    url.resize(size_t(len));
    const size_t a = url.find_first_not_of(L" \t\r\n"), b = url.find_last_not_of(L" \t\r\n");
    url = a == std::wstring::npos ? L"" : url.substr(a, b - a + 1);
    if (url.empty()) {
        SetFocus(g.url);
        return;
    }
    if (!Jobs::IsValidUrl(url)) {
        MessageBoxW(g.wnd, L"Pega un link que empiece con http:// o https://.", kAppName, MB_ICONWARNING);
        return;
    }
    const bool newBatch = !g.dl.Busy();  // antes de EnsureTools, que puede encolar la instalación
    const bool installed = Jobs::ToolsReady();
    if (!EnsureTools()) return;
    // Una vez por día, antes de bajar, se busca una versión nueva de yt-dlp (YouTube cambia
    // seguido). Recién instalado ya es la última.
    const std::wstring today = Today();
    if (g.cfg.ytdlpChecked != today) {
        if (installed) g.dl.UpdateYtDlp();
        g.cfg.ytdlpChecked = today;
        SaveConfig(g.cfg);
    }
    if (newBatch) g.autoplayNext = true;  // suena el primero que termine de esta tanda
    g.dl.Add(url, g.cfg.library, g.cfg.voiceQuality);
    SetWindowTextW(g.url, L"");
    UpdateStrip();
}

// ------------------------------------------------------------------ transcripción
void StartTranscription(const std::wstring& path) {
    const int i = IndexOf(path);
    // El idioma de la ficha (de los metadatos de yt-dlp) ahorra la detección.
    g.tr.Transcribe(path, i >= 0 ? g.items[size_t(i)].lang : L"", g.cfg.threads);
    UpdateRows();  // "En cola"
}

// Pausar = terminar el proceso; el .srt.part queda y "Transcribir" sigue desde ahí.
void PauseTranscription() {
    g.pausing = g.tr.CurrentItem();
    g.tr.Cancel();
}

// El modelo (~638 MB) no viene con la app: la primera vez se pide permiso para bajarlo.
void TranscribeSelected() {
    const std::wstring path = SelectedPath();
    if (path.empty() || g.tr.Queued(path)) return;
    if (g.tr.Busy() && SamePath(g.tr.CurrentItem(), path)) return PauseTranscription();
    if (!Jobs::CpuCanTranscribe()) {
        MessageBoxW(g.wnd,
                    L"Este procesador no tiene AVX2, que la transcripción necesita.\n"
                    L"Lo tienen los procesadores Intel desde 2013 (Haswell) y AMD desde 2015.",
                    kAppName, MB_ICONWARNING);
        return;
    }
    if (!Jobs::ModelPath().empty()) return StartTranscription(path);
    if (!g.waitingModel.empty()) {  // el modelo ya se está bajando
        g.waitingModel = path;
        return;
    }
    const int r = MessageBoxW(g.wnd,
                              L"Para transcribir, Lil Station necesita el modelo Parakeet de NVIDIA (~638 MB), "
                              L"que no viene incluido.\n\n"
                              L"Se baja de huggingface.co (ggml-org/parakeet-GGUF), se comprueba que no esté "
                              L"alterado y se guarda en %LOCALAPPDATA%\\Lil Station\\models.\n\n"
                              L"Mientras transcribe usa alrededor de 1 GB de RAM; al terminar la libera.\n\n"
                              L"¿Bajarlo ahora?",
                              kAppName, MB_YESNO | MB_ICONQUESTION);
    if (r != IDYES) return;
    g.waitingModel = path;
    g.dl.InstallModel();
    UpdateStrip();
}

void OnTranscribeEvent(JobEvent e) {
    switch (e) {
        case JobStatus: {
            const std::wstring s = g.tr.Status();
            if (!s.empty()) SetStatus(s);
            UpdateRows();
            // Cada aviso es un trozo nuevo en el .srt.part: la vista se va llenando sola.
            if (SamePath(g.tr.CurrentItem(), g.shown)) UpdateShown(true);
            break;
        }
        case JobFinished:
            for (const JobResult& r : g.tr.TakeFinished()) {
                SaveFicha(r.path, L"Estado", L"Transcrito");
                SaveFicha(r.path, L"Subtitulos", L"parakeet");
                const int i = IndexOf(r.path);
                if (i >= 0 && g.items[size_t(i)].lang.empty() && !r.language.empty())
                    SaveFicha(r.path, L"Idioma", r.language);
            }
            Refresh();
            UpdateShown(true);  // el .part pasó a llamarse .srt
            break;
        case JobMessage: SetStatus(g.tr.Message()); break;
        case JobIdle:
            if (!g.pausing.empty()) {
                SaveFicha(g.pausing, L"Estado", L"En pausa");
                SetStatus(L"Transcripción en pausa. \"Transcribir\" la continúa.");
                g.pausing.clear();
            } else if (g.tr.Message().empty()) {
                SetStatus(L"Transcripción terminada.");
            }
            Refresh();
            UpdateShown(true);
            break;
    }
}

// ------------------------------------------------------------------ descargas (avisos)
void OnDownloadEvent(JobEvent e) {
    switch (e) {
        case JobStatus:  // el avance se ve en la franja y en la fila de la lista
            UpdateStrip();
            UpdateRows();
            break;
        case JobFinished: {
            std::wstring first;
            for (const JobResult& it : g.dl.TakeFinished()) {
                SaveFicha(it.path, L"Url", it.url);
                if (!it.language.empty()) SaveFicha(it.path, L"Idioma", it.language);
                if (it.duration > 0) SaveDuration(it.path, it.duration);
                if (first.empty()) first = it.path;
            }
            Refresh();
            // Suena apenas termina de bajar, pero nunca interrumpe lo que ya está sonando.
            if (g.autoplayNext && !first.empty() && !g.player.IsPlaying()) PlayIndex(IndexOf(first));
            g.autoplayNext = false;
            break;
        }
        case JobMessage: SetStatus(g.dl.Message()); break;
        case JobIdle:
            UpdateStrip();
            UpdateRows();
            if (g.dl.Message().empty()) SetStatus(g.dlCancelled ? L"Descarga cancelada." : L"Descarga terminada.");
            g.dlCancelled = false;
            g.autoplayNext = false;
            // Si se estaba bajando el modelo y quedó listo, empieza la transcripción pedida.
            if (!g.waitingModel.empty() && !Jobs::ModelPath().empty()) StartTranscription(g.waitingModel);
            g.waitingModel.clear();
            break;
    }
}

// ------------------------------------------------------------------ teclas globales
// RegisterHotKey funciona con otra app en primer plano. Si otra app ya tiene la combinación
// falla, y se avisa en la barra de estado: nunca se intenta quitársela.
void RegisterHotkeys() {
    std::wstring failed;
    for (int a = 0; a < ActCount; ++a) {
        const Hotkey& k = g.cfg.keys[a];
        if (k.vk && !RegisterHotKey(g.wnd, a + 1, k.mods | MOD_NOREPEAT, k.vk))
            failed += (failed.empty() ? L"" : L", ") + HotkeyToText(k);
    }
    if (!failed.empty()) SetStatus(L"Teclas ocupadas por otra aplicación: " + failed + L". Se cambian en config.ini.");
}

// ------------------------------------------------------------------ apariencia
HFONT MakeFont(const wchar_t* face, int px, int weight = FW_NORMAL) {
    return CreateFontW(-S(px), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, face);
}

void DeleteFonts(Fonts& f) {
    for (HFONT h : {f.ui, f.uiSemi, f.meta, f.metaSemi, f.title, f.phrase, f.glyph, f.glyphSmall, f.glyphBig, f.jump, f.text})
        if (h) DeleteObject(h);
    f = Fonts{};
}

// Colores, fuentes e íconos según el estilo, los colores del estilo y el DPI. Se llama al
// crear la ventana, al cambiar de estilo y al pasar a un monitor con otro DPI.
void ApplyTheme() {
    const StyleDef& st = kStyles[g.cfg.look.style];
    g.theme = MakeTheme(g.cfg.look.style, g.cfg.look.Current());

    Fonts old = g.f;  // se borran después de que los controles tengan las nuevas
    const wchar_t* ui = L"Segoe UI";
    g.f.ui = CreateFontW(-MulDiv(9, g.dpi, 72), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                         OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, ui);
    g.f.uiSemi = CreateFontW(-MulDiv(9, g.dpi, 72), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, ui);
    g.f.meta = MakeFont(ui, 11);
    g.f.metaSemi = MakeFont(ui, 11, FW_SEMIBOLD);
    g.f.title = MakeFont(ui, 13, FW_SEMIBOLD);
    g.f.phrase = MakeFont(ui, 14);
    g.f.glyph = MakeFont(L"Segoe MDL2 Assets", 16);
    g.f.glyphSmall = MakeFont(L"Segoe MDL2 Assets", 12);
    g.f.glyphBig = MakeFont(L"Segoe MDL2 Assets", 32);
    g.f.jump = MakeFont(ui, 8, FW_BOLD);
    g.f.text = MakeFont(FontExists(st.font) ? st.font : st.fontAlt, st.fontPx);

    if (g.bgBrush) DeleteObject(g.bgBrush);
    g.bgBrush = CreateSolidBrush(g.theme.bg);

    SendMessageW(g.url, WM_SETFONT, WPARAM(g.f.ui), TRUE);
    g.view.SetTheme(g.theme, g.f.text, g.f.meta, g.f.metaSemi, g.dpi);
    g.lib.SetTheme(g.theme, g.f.ui, g.f.meta, g.dpi);
    DeleteFonts(old);

    // Barra de título oscura con fondos oscuros. Documentado desde Windows 11; en Windows 10
    // puede no tener efecto (PROBAR). 20 = DWMWA_USE_IMMERSIVE_DARK_MODE.
    const BOOL dark = IsDark(g.theme.bg);
    DwmSetWindowAttribute(g.wnd, 20, &dark, sizeof(dark));
    // Sin esto, el marco conserva el color anterior hasta que la ventana se activa de nuevo.
    SetWindowPos(g.wnd, nullptr, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ------------------------------------------------------------------ dibujo
void Fill(HDC dc, const RECT& r, COLORREF c) {
    SetDCBrushColor(dc, c);
    FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
}

void Text(HDC dc, HFONT f, COLORREF c, const std::wstring& s, RECT r, UINT fmt) {
    SelectObject(dc, f);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), -1, &r, fmt | DT_NOPREFIX);
}

constexpr UINT kCenter = DT_CENTER | DT_VCENTER | DT_SINGLELINE;
constexpr UINT kLeftLine = DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS;

void Glyph(HDC dc, HFONT f, COLORREF c, wchar_t glyph, const wchar_t* fallback, const RECT& r) {
    if (g.mdl2)
        Text(dc, f, c, std::wstring(1, glyph), r, kCenter);
    else
        Text(dc, g.f.ui, c, fallback, r, kCenter);
}

int TextWidth(HDC dc, HFONT f, const wchar_t* s) {
    SelectObject(dc, f);
    SIZE sz{};
    GetTextExtentPoint32W(dc, s, int(wcslen(s)), &sz);
    return sz.cx;
}

// Pincel y lápiz de un color para Ellipse/RoundRect/Polygon.
void Solid(HDC dc, COLORREF fill, COLORREF edge) {
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(DC_PEN));
    SetDCBrushColor(dc, fill);
    SetDCPenColor(dc, edge);
}

// Botón con texto: el principal en acento; el resto con borde.
void DrawButton(HDC dc, int id, const wchar_t* text, bool primary) {
    const Theme& t = g.theme;
    const RECT& r = g.hot[id];
    const bool hot = g.hover == id;
    if (primary) {
        const COLORREF bg = hot ? Mix(RGB(255, 255, 255), t.accent, 10) : t.accent;
        Solid(dc, bg, bg);
    } else {
        Solid(dc, hot ? t.hover : t.bg, t.border);
    }
    RoundRect(dc, r.left, r.top, r.right, r.bottom, S(6), S(6));
    Text(dc, g.f.ui, primary ? t.onAccent : t.text, text, r, kCenter);
}

// Ícono de salto ("10 s") dibujado a mano: una flecha circular con el número adentro.
// Atrás gira en sentido antihorario y adelante en sentido horario; la punta queda arriba.
void DrawJump(HDC dc, const RECT& r, int seconds, bool back, COLORREF c) {
    const int cx = (r.left + r.right) / 2, cy = (r.top + r.bottom) / 2, R = S(9);
    auto at = [&](double deg) {
        const double a = deg * 3.14159265358979 / 180;
        return POINT{cx + int(std::lround(R * std::cos(a))), cy - int(std::lround(R * std::sin(a)))};
    };
    // Arc dibuja en sentido antihorario de "desde" a "hasta"; el hueco queda junto a la punta.
    const POINT from = at(back ? 120 : 90), to = at(back ? 90 : 60);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, S(3) / 2), c);
    HGDIOBJ oldPen = SelectObject(dc, pen);
    Arc(dc, cx - R, cy - R, cx + R + 1, cy + R + 1, from.x, from.y, to.x, to.y);
    SelectObject(dc, oldPen);
    DeleteObject(pen);
    const int dir = back ? -1 : 1, top = cy - R;
    const POINT head[] = {{cx + dir * S(4), top}, {cx - dir * S(1), top - S(4)}, {cx - dir * S(1), top + S(4)}};
    Solid(dc, c, c);
    Polygon(dc, head, 3);
    Text(dc, g.f.jump, c, std::to_wstring(seconds), RECT{cx - R, cy - R + S(1), cx + R + 1, cy + R + 1}, kCenter);
}

std::wstring LangName(const std::wstring& code) {
    if (!_wcsnicmp(code.c_str(), L"es", 2)) return L"español";
    if (!_wcsnicmp(code.c_str(), L"en", 2)) return L"inglés";
    return code;
}

// "https://www.youtube.com/watch?v=..." -> "youtube.com"
std::wstring Host(const std::wstring& url) {
    size_t a = url.find(L"://");
    a = a == std::wstring::npos ? 0 : a + 3;
    std::wstring h = url.substr(a, url.find_first_of(L"/?#", a) - a);
    if (!_wcsnicmp(h.c_str(), L"www.", 4)) h.erase(0, 4);
    return h;
}

// Miniatura cuadrada de size x size: el centro de la imagen, escalado con WIC (viene con Windows).
// WebP lo abre WIC solo si está la extensión "WebP Image Extensions" (viene en Windows 10 1809+,
// probado); si no, o si la imagen está dañada, devuelve nullptr y se dibujan los auriculares.
HBITMAP LoadThumb(const std::wstring& file, int size) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> wic;
    ComPtr<IWICBitmapDecoder> dec;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
        FAILED(wic->CreateDecoderFromFilename(file.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &dec)) ||
        FAILED(dec->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h)
        return nullptr;
    const UINT side = std::min(w, h);
    const WICRect r{INT((w - side) / 2), INT((h - side) / 2), INT(side), INT(side)};
    if (FAILED(wic->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &r)) ||
        FAILED(wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(clip.Get(), UINT(size), UINT(size), WICBitmapInterpolationModeFant)) ||
        FAILED(wic->CreateFormatConverter(&conv)) ||
        FAILED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0,
                                WICBitmapPaletteTypeCustom)))
        return nullptr;
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(bi.bmiHeader), size, -size, 1, 32, BI_RGB};  // alto negativo: de arriba hacia abajo
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bmp && FAILED(conv->CopyPixels(nullptr, UINT(size) * 4, UINT(size) * UINT(size) * 4, static_cast<BYTE*>(bits)))) {
        DeleteObject(bmp);
        bmp = nullptr;
    }
    return bmp;
}

// La miniatura se carga al cambiar de audio o de DPI (no en cada repintado).
void UpdateThumb(int size) {
    if (SamePath(g.thumbFor, g.current) && g.thumbDpi == g.dpi) return;
    if (g.thumb) DeleteObject(g.thumb);
    g.thumbFor = g.current;
    g.thumbDpi = g.dpi;
    const std::wstring file = g.current.empty() ? L"" : ThumbnailPath(g.current);
    g.thumb = file.empty() ? nullptr : LoadThumb(file, size);
}

// Franja de descarga: qué se baja, una barra de avance y el detalle. Mientras yt-dlp busca el
// audio, los segundos cuentan, para que se vea que algo está pasando.
void PaintStrip(HDC dc) {
    const Theme& t = g.theme;
    const RECT& s = g.rcStrip;
    Fill(dc, s, t.hover);
    const JobProgress p = g.dl.Progress();
    const int l = S(14), r = s.right - S(14);
    const RECT& cancel = g.hot[HotCancel];
    Text(dc, g.f.uiSemi, t.text, p.title.empty() ? L"Preparando…" : p.title,
         RECT{l, s.top + S(6), cancel.left - S(8), s.top + S(26)}, kLeftLine);
    if (g.hover == HotCancel) Fill(dc, cancel, t.track);
    Text(dc, g.f.meta, g.hover == HotCancel ? t.text : t.mute, L"Cancelar", cancel, kCenter);
    const RECT bar{l, s.top + S(29), r, s.top + S(33)};
    Fill(dc, bar, t.track);
    if (p.fraction >= 0) Fill(dc, RECT{bar.left, bar.top, bar.left + int((bar.right - bar.left) * p.fraction), bar.bottom}, t.accent);
    std::wstring detail = p.text.empty() ? L"En cola…" : p.text;
    if (p.since) detail += L" " + std::to_wstring((GetTickCount64() - p.since) / 1000) + L" s";
    Text(dc, g.f.meta, t.text, detail, RECT{l, s.top + S(36), r, s.bottom - S(4)}, kLeftLine);
}

void PaintChrome(HDC dc, const RECT& rc) {
    const Theme& t = g.theme;
    Fill(dc, rc, t.bg);
    SetBkMode(dc, TRANSPARENT);
    const bool open = !g.current.empty();
    const double dur = g.player.Duration(), pos = g.dragging ? g.dragPos : g.pos;
    const int item = IndexOf(g.current);

    // Cabecera "ahora suena".
    Fill(dc, g.rcThumb, t.border);
    RECT in = g.rcThumb;
    InflateRect(&in, -1, -1);
    UpdateThumb(in.right - in.left);
    if (g.thumb) {
        HDC src = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(src, g.thumb);
        BitBlt(dc, in.left, in.top, in.right - in.left, in.bottom - in.top, src, 0, 0, SRCCOPY);
        SelectObject(src, old);
        DeleteDC(src);
    } else {
        Fill(dc, in, t.hover);
        Glyph(dc, g.f.glyphBig, t.mute, kGlyphHeadphones, L"♪", in);
    }
    Text(dc, g.f.title, open ? t.text : t.mute, FormatTime(pos), g.rcTime, kCenter);
    if (item >= 0) {
        const LibraryItem& it = g.items[size_t(item)];
        Text(dc, g.f.title, t.text, it.title, g.rcTitle, kLeftLine);
        std::wstring meta = it.url.empty() ? L"Archivo local" : Host(it.url);
        if (!it.lang.empty()) meta += L" · " + LangName(it.lang);
        Text(dc, g.f.meta, t.mute, meta, g.rcMeta, kLeftLine);
    } else {
        Text(dc, g.f.title, t.mute, L"Nada sonando", g.rcTitle, DT_SINGLELINE | DT_VCENTER);
    }
    const Cue* cue = open && SamePath(g.shown, g.current) ? g.view.Current() : nullptr;
    if (cue) Text(dc, g.f.phrase, t.text, cue->text, g.rcPhrase, DT_WORDBREAK | DT_EDITCONTROL | DT_END_ELLIPSIS);
    if (g.hover == HotFold) Fill(dc, g.hot[HotFold], t.hover);
    Glyph(dc, g.f.glyphSmall, t.mute, g.collapsed ? kGlyphDown : kGlyphUp, g.collapsed ? L"v" : L"^", g.hot[HotFold]);

    // Transporte.
    for (int h : {HotPrev, HotBack, HotFwd, HotNext})
        if (g.hover == h) Fill(dc, g.hot[h], t.hover);
    Glyph(dc, g.f.glyph, t.text, kGlyphPrev, L"|<", g.hot[HotPrev]);
    Glyph(dc, g.f.glyph, t.text, kGlyphNext, L">|", g.hot[HotNext]);
    DrawJump(dc, g.hot[HotBack], g.cfg.shortJump, true, t.text);
    DrawJump(dc, g.hot[HotFwd], g.cfg.shortJump, false, t.text);
    const RECT& pb = g.hot[HotPlay];
    const COLORREF playBg = g.hover == HotPlay ? Mix(RGB(255, 255, 255), t.accent, 10) : t.accent;
    Solid(dc, playBg, playBg);
    Ellipse(dc, pb.left, pb.top, pb.right, pb.bottom);
    Glyph(dc, g.f.glyph, t.onAccent, g.player.IsPlaying() ? kGlyphPause : kGlyphPlay,
          g.player.IsPlaying() ? L"||" : L">", pb);

    const RECT& sk = g.hot[HotSeek];
    const int ty = (sk.top + sk.bottom) / 2 - S(1);
    Fill(dc, RECT{sk.left, ty, sk.right, ty + S(3)}, t.track);
    if (open && dur > 0) {
        const int px = sk.left + int((sk.right - sk.left) * std::clamp(pos / dur, 0.0, 1.0));
        Fill(dc, RECT{sk.left, ty, px, ty + S(3)}, t.accent);
        Solid(dc, t.accent, t.accent);
        Ellipse(dc, px - S(5), ty + S(1) - S(5), px + S(6), ty + S(1) + S(6));
    }
    Text(dc, g.f.meta, t.mute, open ? FormatTime(dur) : L"", g.rcDur, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    const RECT& sp = g.hot[HotSpeed];
    Solid(dc, g.hover == HotSpeed ? t.hover : t.bg, t.border);
    RoundRect(dc, sp.left, sp.top, sp.right, sp.bottom, S(22), S(22));
    Text(dc, g.f.meta, t.text, SpeedText(SpeedIndex()), sp, kCenter);

    if (g.collapsed) return;
    if (g.strip) PaintStrip(dc);

    // Pestañas.
    Fill(dc, RECT{0, g.rcTabs.top, rc.right, g.rcTabs.top + 1}, t.border);
    for (int i = 0; i < 2; ++i) {
        const RECT& r = g.hot[HotTabTranscript + i];
        const bool on = g.tab == i;
        Text(dc, on ? g.f.uiSemi : g.f.ui, on || g.hover == HotTabTranscript + i ? t.text : t.mute, kTabNames[i], r,
             kCenter);
        if (on) Fill(dc, RECT{r.left, r.bottom - S(2), r.right, r.bottom}, t.accent);
    }
    Fill(dc, RECT{0, g.rcContent.top, rc.right, g.rcContent.top + 1}, t.border);

    // Biblioteca: campo del link (el control de Windows va adentro, sin borde) y los botones.
    if (g.tab == TabLibrary) {
        const RECT& box = g.hot[HotUrl];
        Fill(dc, box, g.urlFocus ? t.accent : t.border);
        Fill(dc, RECT{box.left + 1, box.top + 1, box.right - 1, box.bottom - 1}, t.bg);
        Text(dc, g.f.ui, t.mute, L"Link", RECT{box.left + S(10), box.top, box.right, box.bottom}, kLeftLine);
        DrawButton(dc, HotAdd, L"Agregar", true);
        DrawButton(dc, HotImport, L"Importar…", false);
    }

    // Barra de estado: mensaje, "Seguir audio", RAM, ajustes y Salir.
    Fill(dc, RECT{0, g.rcStatus.top, rc.right, g.rcStatus.top + 1}, t.border);
    Text(dc, g.f.meta, t.mute, g.statusText, g.rcStatusText, kLeftLine);
    const RECT& fw = g.hot[HotFollow];
    const int sy = (fw.top + fw.bottom) / 2;
    const RECT sw{fw.left, sy - S(6), fw.left + S(24), sy + S(7)};
    Solid(dc, g.follow ? t.accent : t.track, g.follow ? t.accent : t.track);
    RoundRect(dc, sw.left, sw.top, sw.right, sw.bottom, S(13), S(13));
    const int kx = g.follow ? sw.right - S(11) : sw.left + S(2);
    Solid(dc, g.follow ? t.onAccent : t.bg, g.follow ? t.onAccent : t.bg);
    Ellipse(dc, kx, sw.top + S(2), kx + S(9), sw.top + S(11));
    Text(dc, g.f.meta, g.hover == HotFollow ? t.text : t.mute, L"Seguir audio",
         RECT{sw.right + S(6), fw.top, fw.right, fw.bottom}, DT_SINGLELINE | DT_VCENTER);
    Text(dc, g.f.meta, t.mute, g.ramText, g.rcRam, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    if (g.hover == HotMenu) Fill(dc, g.hot[HotMenu], t.hover);
    Glyph(dc, g.f.glyphSmall, g.hover == HotMenu ? t.text : t.mute, kGlyphSettings, L"...", g.hot[HotMenu]);
    const bool exitHot = g.hover == HotExit;
    if (exitHot) Fill(dc, g.hot[HotExit], RGB(0xc4, 0x2b, 0x1c));
    Glyph(dc, g.f.glyphSmall, exitHot ? RGB(255, 255, 255) : t.mute, kGlyphPower, L"X", g.hot[HotExit]);
}

// ------------------------------------------------------------------ disposición
HWND Make(const wchar_t* cls, const wchar_t* text, DWORD style, int id, DWORD exStyle = 0) {
    return CreateWindowExW(exStyle, cls, text, WS_CHILD | style, 0, 0, 0, 0, g.wnd, HMENU(INT_PTR(id)),
                           GetModuleHandleW(nullptr), nullptr);
}

void CreateControls() {
    g.url = Make(L"EDIT", L"", ES_AUTOHSCROLL | WS_TABSTOP, IdUrl);  // sin borde: el borde se dibuja
    SendMessageW(g.url, EM_LIMITTEXT, 2048, 0);

    g.lib.Create(g.wnd, IdLib);
    g.lib.onSelect = [](int) { UpdateShown(); };
    g.lib.onActivate = [](int i) { PlayIndex(i); };
    g.lib.onDelete = [](int) { DeleteSelected(); };
    g.lib.onContext = [](int i, POINT p) {
        if (i < 0 || i >= int(g.items.size())) return;
        const bool running = g.tr.Busy() && SamePath(g.tr.CurrentItem(), g.items[size_t(i)].path);
        const std::vector<PopupItem> menu = {
            {1, L"Reproducir"},
            {2, running ? L"Pausar transcripción" : L"Transcribir", false, g.tr.Queued(g.items[size_t(i)].path)},
            {},
            {3, L"Mostrar en el Explorador"},
            {4, L"Borrar…"},
        };
        switch (ShowPopup(g.wnd, RECT{p.x, p.y, p.x, p.y}, menu, g.theme, g.dpi)) {
            case 1: PlayIndex(i); break;
            case 2: TranscribeSelected(); break;
            case 3: ShowInFolder(); break;
            case 4: DeleteSelected(); break;
            default: break;
        }
    };

    g.view.Create(g.wnd, IdView);
    g.view.onSeek = [](double t) {
        // Clic en una línea de un audio que no suena: empieza a sonar desde esa línea.
        if (!SamePath(g.shown, g.current)) PlayIndex(IndexOf(g.shown));
        if (g.current.empty()) return;
        g.player.SeekTo(t);
        ShowPosition(t);
        g.follow = true;  // sigue desde la línea elegida
        g.view.SetFollow(true);
        Redraw(g.hot[HotFollow]);
    };
    g.view.onUnfollow = [] {
        g.follow = false;
        Redraw(g.hot[HotFollow]);
    };
    g.view.onRefollow = [] {
        g.follow = true;
        Redraw(g.hot[HotFollow]);
    };
}

// Alto del cliente que ocupan la cabecera y el transporte (lo único visible contraída).
int MiniHeight() { return S(kHeaderH + kCtrlH); }
// Alto mínimo del cliente con la ventana expandida.
int ExpandedMinHeight() { return MiniHeight() + (g.strip ? S(kStripH) : 0) + S(kTabsH + kMinContentH + kStatusH); }

// De arriba hacia abajo: cabecera, transporte, franja de descarga, pestañas, contenido y barra de estado.
void Layout() {
    RECT rc;
    GetClientRect(g.wnd, &rc);
    const int w = rc.right, h = rc.bottom;
    for (RECT& r : g.hot) r = {};
    HDC dc = GetDC(g.wnd);

    // Cabecera: miniatura con el tiempo debajo; a la derecha título, origen e idioma y la frase.
    g.rcThumb = {S(14), S(14), S(86), S(86)};
    g.rcTime = {S(4), S(90), S(96), S(110)};
    const int x0 = S(100), x1 = std::max(x0, w - S(14));
    g.hot[HotFold] = {x1 - S(26), S(11), x1, S(37)};
    g.rcTitle = {x0, S(14), std::max(x0, int(g.hot[HotFold].left) - S(6)), S(34)};
    g.rcMeta = {x0, S(35), x1, S(52)};
    g.rcPhrase = {x0, S(58), x1, S(kHeaderH) - S(4)};

    // Transporte: anterior, -10 s, play, +10 s, siguiente, barra, duración y velocidad.
    g.rcCtrl = {0, S(kHeaderH), w, MiniHeight()};
    const int cy = S(kHeaderH) + S(18);
    int x = S(10);
    auto button = [&](int id, int size, int margin) {
        x += S(margin);
        g.hot[id] = {x, cy - S(size) / 2, x + S(size), cy - S(size) / 2 + S(size)};
        x += S(size) + S(margin);
    };
    button(HotPrev, 32, 0);
    button(HotBack, 32, 0);
    button(HotPlay, 36, 4);
    button(HotFwd, 32, 0);
    button(HotNext, 32, 0);
    const int speedW = TextWidth(dc, g.f.meta, L"2.0×") + S(20);
    g.hot[HotSpeed] = {w - S(12) - speedW, cy - S(11), w - S(12), cy + S(11)};
    const int durW = TextWidth(dc, g.f.meta, L"00:00:00");
    g.rcDur = {g.hot[HotSpeed].left - S(10) - durW, cy - S(10), g.hot[HotSpeed].left - S(10), cy + S(10)};
    g.hot[HotSeek] = {x + S(10), cy - S(11), std::max(x + S(10), int(g.rcDur.left) - S(8)), cy + S(11)};

    // Franja de descarga (solo mientras se baja algo).
    g.rcStrip = {0, MiniHeight(), w, MiniHeight() + (g.strip ? S(kStripH) : 0)};
    if (g.strip) {
        const int cw = TextWidth(dc, g.f.meta, L"Cancelar") + S(16);
        g.hot[HotCancel] = {w - S(8) - cw, g.rcStrip.top + S(5), w - S(8), g.rcStrip.top + S(27)};
    }

    // Pestañas y barra de estado.
    g.rcTabs = {0, g.rcStrip.bottom, w, g.rcStrip.bottom + S(kTabsH)};
    int tx = S(12);
    for (int i = 0; i < 2; ++i) {
        const int tw = TextWidth(dc, g.f.uiSemi, kTabNames[i]) + S(28);
        g.hot[HotTabTranscript + i] = {tx, g.rcTabs.top + 1, tx + tw, g.rcTabs.bottom};
        tx += tw;
    }
    g.rcStatus = {0, std::max(int(g.rcTabs.bottom), h - S(kStatusH)), w, h};
    const int sy = (g.rcStatus.top + g.rcStatus.bottom) / 2;
    g.hot[HotExit] = {w - S(8) - S(26), sy - S(11), w - S(8), sy + S(11)};
    g.hot[HotMenu] = {g.hot[HotExit].left - S(2) - S(26), sy - S(11), g.hot[HotExit].left - S(2), sy + S(11)};
    const int ramW = TextWidth(dc, g.f.meta, L"RAM 000.0 MB");
    g.rcRam = {g.hot[HotMenu].left - S(8) - ramW, g.rcStatus.top, g.hot[HotMenu].left - S(8), h};
    const int followW = S(24 + 6) + TextWidth(dc, g.f.meta, L"Seguir audio");
    g.hot[HotFollow] = {g.rcRam.left - S(12) - followW, g.rcStatus.top + 1, g.rcRam.left - S(12), h};
    g.rcStatusText = {S(12), g.rcStatus.top, std::max(S(12), int(g.hot[HotFollow].left) - S(10)), h};
    g.rcContent = {0, g.rcTabs.bottom, w, g.rcStatus.top};

    // Biblioteca: fila del link arriba ([Link ______] [Agregar] [Importar…]) y la lista debajo.
    const RECT& c = g.rcContent;
    const int pad = S(12), by = c.top + 1 + S(10), bh = S(kLibBarH);
    const int impW = TextWidth(dc, g.f.ui, L"Importar…") + S(28), addW = TextWidth(dc, g.f.ui, L"Agregar") + S(28);
    g.hot[HotImport] = {w - pad - impW, by, w - pad, by + bh};
    g.hot[HotAdd] = {g.hot[HotImport].left - S(6) - addW, by, g.hot[HotImport].left - S(6), by + bh};
    g.hot[HotUrl] = {pad, by, std::max(pad, int(g.hot[HotAdd].left) - S(6)), by + bh};
    const int labelW = TextWidth(dc, g.f.ui, L"Link") + S(18);
    TEXTMETRICW tm{};
    SelectObject(dc, g.f.ui);
    GetTextMetricsW(dc, &tm);
    ReleaseDC(g.wnd, dc);

    const bool showTr = !g.collapsed && g.tab == TabTranscript, showLib = !g.collapsed && g.tab == TabLibrary;
    if (g.collapsed) {  // modo mini: sin franja, pestañas, contenido ni barra de estado
        for (int i = HotTabTranscript; i < HotCount; ++i) g.hot[i] = {};
        g.rcStatusText = g.rcRam = g.rcStrip = {};
    } else if (!showLib) {
        g.hot[HotUrl] = g.hot[HotAdd] = g.hot[HotImport] = {};
    }

    // Contenido de la pestaña elegida (debajo de la línea divisoria).
    MoveWindow(g.view.Hwnd(), 0, c.top + 1, w, std::max(0, int(c.bottom - c.top) - 1), TRUE);
    ShowWindow(g.view.Hwnd(), showTr ? SW_SHOWNA : SW_HIDE);
    const RECT& box = g.hot[HotUrl];
    const int eh = tm.tmHeight + S(2);
    MoveWindow(g.url, box.left + labelW, by + (bh - eh) / 2, std::max(0, int(box.right) - S(8) - int(box.left) - labelW),
               eh, TRUE);
    const int listTop = by + bh + S(10);
    MoveWindow(g.lib.Hwnd(), 0, listTop, w, std::max(0, int(c.bottom) - listTop), TRUE);
    ShowWindow(g.url, showLib ? SW_SHOWNA : SW_HIDE);
    ShowWindow(g.lib.Hwnd(), showLib ? SW_SHOWNA : SW_HIDE);
}

void SetTab(int t) {
    g.tab = t;
    if (t == TabLibrary) Refresh();  // por si se agregaron archivos a mano en la carpeta
    Layout();
    InvalidateRect(g.wnd, nullptr, FALSE);
}

// Diferencia entre el alto de la ventana y el de su área cliente (título y bordes).
int NonClientHeight() {
    RECT wr, cr;
    GetWindowRect(g.wnd, &wr);
    GetClientRect(g.wnd, &cr);
    return (wr.bottom - wr.top) - cr.bottom;
}

// El chevron deja solo la cabecera y el transporte (modo mini), y vuelve al alto anterior.
void ToggleCollapsed() {
    if (IsZoomed(g.wnd)) ShowWindow(g.wnd, SW_RESTORE);
    RECT wr;
    GetWindowRect(g.wnd, &wr);
    const int nc = NonClientHeight();
    if (!g.collapsed) g.expandedH = wr.bottom - wr.top;
    g.collapsed = !g.collapsed;
    const int height = g.collapsed ? nc + MiniHeight() : std::max(g.expandedH, nc + ExpandedMinHeight());
    SetWindowPos(g.wnd, nullptr, 0, 0, wr.right - wr.left, height, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    Layout();
    InvalidateRect(g.wnd, nullptr, FALSE);
}

double PosFromX(int x) {
    const RECT& s = g.hot[HotSeek];
    const double f = s.right > s.left ? double(x - s.left) / (s.right - s.left) : 0;
    return std::clamp(f, 0.0, 1.0) * g.player.Duration();
}

int HitTest(POINT p) {
    for (int i = HotNone + 1; i < HotCount; ++i)
        if (PtInRect(&g.hot[i], p)) return i;
    return HotNone;
}

void SetHover(int h) {
    if (h == g.hover) return;
    Redraw(g.hot[g.hover]);
    g.hover = h;
    Redraw(g.hot[g.hover]);
}

// Estilo y colores, con vista previa (appearance.cpp). Solo cambia algo con Aceptar o Aplicar.
void ShowAppearanceWindow() {
    ShowAppearance(g.wnd, g.cfg.look, g.dpi, [](const Appearance& a) {
        g.cfg.look = a;
        ApplyTheme();
        Layout();
        InvalidateRect(g.wnd, nullptr, TRUE);
        SaveConfig(g.cfg);
    });
}

// Menú del botón de ajustes (reemplaza la barra de menú). shortcut: la calidad vive acá hasta
// que exista Opciones (con Teclas, etc.).
void ShowSettingsMenu() {
    enum { MAppearance = 100, MVoice = 200, MNormal, MFolder, MOpenFolder, MAbout };
    std::vector<PopupItem> m;
    m.push_back({MAppearance, L"Apariencia (estilo y colores)…"});
    m.push_back({});
    m.push_back({0, L"Calidad de descarga", false, false, true});
    m.push_back({MVoice, L"Voz (~22 MB por hora)", g.cfg.voiceQuality});
    m.push_back({MNormal, L"Normal (~58 MB por hora)", !g.cfg.voiceQuality});
    m.push_back({});
    m.push_back({MFolder, L"Cambiar carpeta de la biblioteca…"});
    m.push_back({MOpenFolder, L"Abrir carpeta de la biblioteca"});
    m.push_back({});
    m.push_back({MAbout, L"Acerca de Lil Station"});
    const int id = ShowPopup(g.wnd, ScreenRect(g.hot[HotMenu]), m, g.theme, g.dpi, true, true);
    switch (id) {
        case MAppearance: ShowAppearanceWindow(); break;
        case MVoice: g.cfg.voiceQuality = true; break;
        case MNormal: g.cfg.voiceQuality = false; break;
        case MFolder: ChooseFolder(); break;
        case MOpenFolder: ShellExecuteW(g.wnd, L"open", g.cfg.library.c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case MAbout: About(); break;
        default: break;
    }
}

void ShowSpeedMenu() {
    std::vector<PopupItem> m;
    for (int i = 0; i < kSpeedCount; ++i) m.push_back({1 + i, SpeedText(i), i == SpeedIndex()});
    const int id = ShowPopup(g.wnd, ScreenRect(g.hot[HotSpeed]), m, g.theme, g.dpi, true);
    if (id > 0) ApplySpeed(id - 1);
}

void OnHot(int h) {
    switch (h) {
        case HotFold: ToggleCollapsed(); break;
        case HotPrev: DoAction(ActPrev); break;
        case HotBack: DoAction(ActBackShort); break;
        case HotPlay: DoAction(ActPlayPause); break;
        case HotFwd: DoAction(ActFwdShort); break;
        case HotNext: DoAction(ActNext); break;
        case HotSpeed: ShowSpeedMenu(); break;
        case HotTabTranscript: SetTab(TabTranscript); break;
        case HotTabLibrary: SetTab(TabLibrary); break;
        case HotCancel:
            g.dlCancelled = true;
            g.dl.Cancel();
            break;
        case HotUrl: SetFocus(g.url); break;
        case HotAdd: AddLink(); break;
        case HotImport: ImportFile(); break;
        case HotFollow:
            g.follow = !g.follow;
            g.view.SetFollow(g.follow);  // al volver a marcarlo, salta a la línea actual
            Redraw(g.hot[HotFollow]);
            break;
        case HotMenu: ShowSettingsMenu(); break;
        case HotExit: DestroyWindow(g.wnd); break;
        default: break;
    }
}

void OnPlayerEvent(PlayerEvent e) {
    switch (e) {
        case EvOpened: {
            const double d = g.player.Duration();
            ShowPosition(g.player.Position());
            InvalidateRect(g.wnd, nullptr, FALSE);
            // Se guarda la duración en la ficha para mostrarla sin abrir el audio la próxima vez.
            const int i = IndexOf(g.player.CurrentPath());
            if (i >= 0 && d > 0 && std::fabs(g.items[size_t(i)].duration - d) > 0.5) {
                g.items[size_t(i)].duration = d;
                SaveDuration(g.items[size_t(i)].path, d);
                UpdateRows();
            }
            break;
        }
        case EvState:
            if (g.player.IsPlaying())
                SetTimer(g.wnd, kTimer, 250, nullptr);
            else
                KillTimer(g.wnd, kTimer);
            ShowPosition(g.player.Position());
            UpdateRam();
            break;
        case EvEnded: {
            const int next = IndexOf(g.current) + 1;
            if (next > 0 && next < int(g.items.size()))
                PlayIndex(next);  // sigue con el próximo de la lista
            else
                ShowPosition(g.player.Duration());
            break;
        }
        case EvError:
            SetStatus(g.player.LastError());
            if (g.player.CurrentPath().empty()) {  // no quedó nada abierto
                g.current.clear();
                ResetPositionUi();
            }
            break;
    }
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE: {
            g.wnd = hwnd;
            g.dpi = int(GetDpiForWindow(hwnd));
            CreateControls();
            HDC dc = GetDC(hwnd);  // ¿está la fuente de íconos? Si falta, sus glifos no existen
            HFONT probe = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                      CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH, L"Segoe MDL2 Assets");
            HGDIOBJ old = SelectObject(dc, probe);
            WORD idx = 0;
            g.mdl2 = GetGlyphIndicesW(dc, &kGlyphPlay, 1, &idx, GGI_MARK_NONEXISTING_GLYPHS) == 1 && idx != 0xFFFF;
            SelectObject(dc, old);
            DeleteObject(probe);
            ReleaseDC(hwnd, dc);
            ApplyTheme();
            g.player.Start(hwnd, WM_PLAYER);
            g.dl.Start(hwnd, WM_DOWNLOAD);
            g.tr.Start(hwnd, WM_TRANSCRIBE);
            ApplySpeed(SpeedIndex());
            Refresh();
            UpdateShown(true);
            Layout();
            RegisterHotkeys();
            UpdateRam();
            return 0;
        }
        case WM_SIZE:
            Layout();
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            if (!g.wnd) return 0;  // llega antes de WM_CREATE
            const int nc = NonClientHeight();
            mm->ptMinTrackSize.x = S(400);
            mm->ptMinTrackSize.y = nc + (g.collapsed ? MiniHeight() : ExpandedMinHeight());
            if (g.collapsed) mm->ptMaxTrackSize.y = nc + MiniHeight();  // contraída: alto fijo
            return 0;
        }
        case WM_DPICHANGED: {
            // Otro monitor con otro DPI: fuentes y medidas nuevas, y el tamaño que sugiere Windows.
            g.dpi = HIWORD(wp);
            ApplyTheme();
            const RECT* r = reinterpret_cast<RECT*>(lp);
            SetWindowPos(hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            Layout();  // por si el tamaño no cambió y no llega WM_SIZE
            InvalidateRect(hwnd, nullptr, FALSE);
            return 0;
        }
        case WM_ERASEBKGND: return 1;  // todo se pinta en WM_PAINT, con doble buffer (sin parpadeo)
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            HDC mem = CreateCompatibleDC(dc);
            HBITMAP bmp = CreateCompatibleBitmap(dc, std::max(1L, rc.right), std::max(1L, rc.bottom));
            HGDIOBJ oldBmp = SelectObject(mem, bmp), oldFont = SelectObject(mem, g.f.ui);
            HGDIOBJ oldBrush = SelectObject(mem, GetStockObject(DC_BRUSH)), oldPen = SelectObject(mem, GetStockObject(DC_PEN));
            PaintChrome(mem, rc);
            BitBlt(dc, ps.rcPaint.left, ps.rcPaint.top, ps.rcPaint.right - ps.rcPaint.left,
                   ps.rcPaint.bottom - ps.rcPaint.top, mem, ps.rcPaint.left, ps.rcPaint.top, SRCCOPY);
            SelectObject(mem, oldPen);
            SelectObject(mem, oldBrush);
            SelectObject(mem, oldFont);
            SelectObject(mem, oldBmp);
            DeleteObject(bmp);
            DeleteDC(mem);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = HDC(wp);
            SetTextColor(dc, g.theme.text);
            SetBkColor(dc, g.theme.bg);
            return LRESULT(g.bgBrush);
        }
        case WM_MOUSEMOVE: {
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (g.dragging) {  // mientras se arrastra solo se muestra el tiempo; el salto se hace al soltar
                g.dragPos = PosFromX(p.x);
                Redraw(g.rcCtrl);
                Redraw(g.rcTime);
                return 0;
            }
            if (!g.tracking) {
                TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, hwnd, 0};
                g.tracking = TrackMouseEvent(&t) != 0;
            }
            SetHover(HitTest(p));
            return 0;
        }
        case WM_MOUSELEAVE:
            g.tracking = false;
            SetHover(HotNone);
            return 0;
        case WM_LBUTTONDOWN: {
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            const int h = HitTest(p);
            if (h == HotSeek && !g.current.empty() && g.player.Duration() > 0) {
                SetCapture(hwnd);
                g.dragging = true;
                g.dragPos = PosFromX(p.x);
                Redraw(g.rcCtrl);
                Redraw(g.rcTime);
            } else {
                g.pressed = h;
            }
            return 0;
        }
        case WM_LBUTTONUP: {
            const POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            if (g.dragging) {
                g.dragging = false;  // antes de soltar la captura: WM_CAPTURECHANGED no debe cancelar
                ReleaseCapture();
                g.player.SeekTo(g.dragPos);
                ShowPosition(g.dragPos);
            } else {
                const int h = HitTest(p), pressed = g.pressed;
                g.pressed = HotNone;  // antes de OnHot, que puede abrir un menú con su propio bucle
                if (h != HotNone && h == pressed) OnHot(h);
            }
            return 0;
        }
        case WM_CAPTURECHANGED:
            if (g.dragging) {  // se perdió el mouse a mitad del arrastre: no se salta
                g.dragging = false;
                Redraw(g.rcCtrl);
                Redraw(g.rcTime);
            }
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == IDOK) {  // Enter (IsDialogMessage lo convierte en IDOK)
                if (GetFocus() == g.url)
                    AddLink();
                else
                    PlaySelected();
            } else if (LOWORD(wp) == IdUrl && (HIWORD(wp) == EN_SETFOCUS || HIWORD(wp) == EN_KILLFOCUS)) {
                g.urlFocus = HIWORD(wp) == EN_SETFOCUS;
                Redraw(g.hot[HotUrl]);
            }
            return 0;
        case WM_HOTKEY:
            if (wp >= 1 && wp <= ActCount) DoAction(Action(wp - 1));
            return 0;
        case WM_PLAYER: OnPlayerEvent(PlayerEvent(wp)); return 0;
        case WM_DOWNLOAD: OnDownloadEvent(JobEvent(wp)); return 0;
        case WM_TRANSCRIBE: OnTranscribeEvent(JobEvent(wp)); return 0;
        case WM_TIMER:
            if (wp == kStripTimer) {
                Redraw(g.rcStrip);
                return 0;
            }
            if (!g.dragging) ShowPosition(g.player.Position());
            UpdateRam();
            return 0;
        case WM_DESTROY:
            KillTimer(hwnd, kTimer);
            KillTimer(hwnd, kStripTimer);
            for (int a = 0; a < ActCount; ++a) UnregisterHotKey(hwnd, a + 1);
            // Una descarga o transcripción a medias se corta; su .part queda para continuarla después.
            g.dl.Shutdown();
            g.tr.Shutdown();
            g.playerStopped = g.player.Shutdown();
            SaveConfig(g.cfg);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int show) {
    // Seguridad: la app suele abrirse desde Descargas, donde alguien podría dejar una DLL con
    // el nombre de una de Windows. Desde acá, toda DLL que se cargue (incluidas las "diferidas"
    // del CMakeLists) se busca solo en System32, nunca junto al .exe.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

    // Las ediciones "N" de Windows no traen Media Foundation. Se avisa en vez de fallar al
    // reproducir (la carga diferida de una DLL que no existe cierra la app con una excepción).
    if (!LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        MessageBoxW(nullptr,
                    L"Falta Media Foundation, que Lil Station usa para leer el audio.\n\n"
                    L"En las ediciones \"N\" de Windows se agrega instalando el \"Media Feature Pack\" "
                    L"(Configuración > Aplicaciones > Características opcionales).",
                    kAppName, MB_ICONERROR);
        return 1;
    }

    // Una sola instancia: dos registrarían las mismas teclas globales y la segunda fallaría.
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\LilStation.Instancia");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND w = FindWindowW(kClass, nullptr)) {
            if (IsIconic(w)) ShowWindow(w, SW_RESTORE);
            SetForegroundWindow(w);
        }
        return 0;
    }

    // STA en el hilo de la interfaz: lo piden los diálogos del shell (elegir carpeta, Explorador).
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    // LITE: sin sockets; el reproductor solo lee archivos locales.
    const HRESULT mf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    if (FAILED(mf)) {
        MessageBoxW(nullptr, L"No se pudo iniciar Media Foundation.", kAppName, MB_ICONERROR);
        return 1;
    }

    // Tamaño inicial con el DPI del sistema; WM_CREATE toma después el del monitor de la ventana.
    g.dpi = int(GetDpiForSystem());
    LoadConfig(g.cfg);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.hIcon = HICON(LoadImageW(inst, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                GetSystemMetrics(SM_CYICON), 0));
    wc.hIconSm = HICON(LoadImageW(inst, MAKEINTRESOURCEW(kIconId), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                  GetSystemMetrics(SM_CYSMICON), 0));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);

    // Ventana angosta (~480 px), como en la galería. Sin barra de menú: todo está a la vista o
    // en el botón de ajustes de la barra de estado.
    HWND wnd = CreateWindowExW(0, kClass, kAppName, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT,
                               CW_USEDEFAULT, S(480), S(640), nullptr, nullptr, inst, nullptr);
    if (!wnd) return 1;
    ShowWindow(wnd, show);

    MSG m;
    while (GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(wnd, &m)) continue;  // Tab entre controles y Enter
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }

    // Si el hilo de audio no terminó a tiempo, todavía podría estar usando Media Foundation.
    if (g.playerStopped) MFShutdown();
    if (SUCCEEDED(co)) CoUninitialize();
    CloseHandle(single);
    return 0;
}
