/* PBR-Launcher.exe : lanceur natif minimal qui embarque CPython et exécute launcher\pbr_launcher.pyw.
 *
 * Remplace le chargeur PyInstaller : les exe PyInstaller (même avec un chargeur recompilé, même en mode
 * dossier) sont signalés par des moteurs heuristiques (Bkav Pro W32.Malware, Panda Trj/GdSda). Ici l'exe
 * est un simple programme Win32 compilé avec MinGW : il charge python313.dll depuis son dossier par
 * LoadLibraryW (chargement dynamique : AUCUN import python3x.dll dans la table d'imports, trait qui fait
 * surgir l'heuristique ESET Win64/GenKryptik sur les exe "embarquant Python"), puis lance le script.
 * Utilise les API Unicode (W) partout, un environnement Python isolé (insensible à PYTHONPATH/PYTHONHOME)
 * et le mode UTF-8 forcé (insensible à la page de code Windows 11 Home Single Language).
 *
 * Disposition attendue à côté de l'exe :
 *   python313.dll                vcruntime140.dll  vcruntime140_1.dll
 *   runtime\DLLs\*.pyd + DLL de support (libcrypto/libssl/libffi/zlib1, tcl86t/tk86t)
 *   runtime\Lib\ (bibliothèque standard)   runtime\_tcl_data  runtime\_tk_data  runtime\tcl8
 *   launcher\pbr_launcher.pyw    recomp\  ...              (contenu normal du paquet)
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <wchar.h>

/* python313.dll chargée dynamiquement : signatures des fonctions utilisées (Python.h fournit les types). */
typedef void (*fn_PyPreConfig_InitIsolatedConfig)(PyPreConfig*);
typedef PyStatus (*fn_Py_PreInitialize)(const PyPreConfig*);
typedef void (*fn_PyConfig_InitIsolatedConfig)(PyConfig*);
typedef PyStatus (*fn_PyConfig_SetString)(PyConfig*, wchar_t**, const wchar_t*);
typedef PyStatus (*fn_Py_InitializeFromConfig)(PyConfig*);
typedef void (*fn_PyConfig_Clear)(PyConfig*);
typedef int (*fn_PyStatus_Exception)(PyStatus);
typedef void (*fn_PySys_SetArgv)(int, wchar_t**);
typedef int (*fn_PyRun_SimpleString)(const char*);
typedef PyObject* (*fn_PyErr_Occurred)(void);
typedef void (*fn_PyErr_Print)(void);
typedef void (*fn_Py_Finalize)(void);

static void wdir_of(const wchar_t* path, wchar_t* out, size_t n) {
    wcsncpy(out, path, n - 1);
    out[n - 1] = 0;
    wchar_t* s = wcsrchr(out, L'\\');
    if (s) *s = 0;
    else out[0] = 0;
}

static void fatal_msg(const wchar_t* msg) {
    /* Écrit toujours l'erreur en UTF-8 sur stderr (lu par RecompLauncher) ; n'ouvre pas de boîte modale en mode automatisé. */
    HANDLE herr = GetStdHandle(STD_ERROR_HANDLE);
    if (herr && herr != INVALID_HANDLE_VALUE) {
        char buf[1024];
        int n = WideCharToMultiByte(CP_UTF8, 0, msg, -1, buf, (int)sizeof buf - 2, NULL, NULL);
        if (n > 1) {
            buf[n - 1] = '\n';
            DWORD wr = 0;
            WriteFile(herr, buf, (DWORD)n, &wr, NULL);
        }
    }
    wchar_t rl[16];
    DWORD rlen = GetEnvironmentVariableW(L"RECOMPLAUNCHER", rl, 16);
    if (rlen > 0 && wcscmp(rl, L"1") == 0)
        return;
    MessageBoxW(NULL, msg, L"PBR-Launcher", MB_ICONERROR | MB_OK);
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow) {
    (void)hInst; (void)hPrev; (void)lpCmdLine; (void)nCmdShow;
    /* DPI Per-Monitor v2 (Windows 10/11) charge dynamiquement pour une interface nette sans import supplementaire. */
    {
        HMODULE u32 = GetModuleHandleW(L"user32.dll");
        if (u32) {
            typedef BOOL (WINAPI *fn_SetDpiCtx)(HANDLE);
            typedef BOOL (WINAPI *fn_SetDpiAware)(void);
            fn_SetDpiCtx pCtx = (fn_SetDpiCtx)(void*)GetProcAddress(u32, "SetProcessDpiAwarenessContext");
            if (!pCtx || !pCtx((HANDLE)(intptr_t)-4)) {
                fn_SetDpiAware pAw = (fn_SetDpiAware)(void*)GetProcAddress(u32, "SetProcessDPIAware");
                if (pAw) pAw();
            }
        }
    }
    wchar_t wexe[1024], wroot[1024], wrt[1024], wv[1024], wdll[1024], wscript[1024];
    DWORD len = GetModuleFileNameW(NULL, wexe, (DWORD)(sizeof wexe / sizeof wexe[0]));
    if (!len || len >= sizeof wexe / sizeof wexe[0]) {
        fatal_msg(L"Impossible de déterminer le chemin de l'exécutable.");
        return 1;
    }
    wdir_of(wexe, wroot, sizeof wroot / sizeof wroot[0]);
    _snwprintf(wrt, sizeof wrt / sizeof wrt[0], L"%ls\\runtime", wroot);
    wrt[sizeof wrt / sizeof wrt[0] - 1] = 0;

    /* python313.dll est à côté de l'exe (comme python.exe) ; préfixe Python = runtime\. */
    /* Tcl/Tk trouvent leurs scripts par ces variables (même disposition que le paquet PyInstaller). */
    _snwprintf(wv, sizeof wv / sizeof wv[0], L"%ls\\_tcl_data", wrt);
    wv[sizeof wv / sizeof wv[0] - 1] = 0;
    SetEnvironmentVariableW(L"TCL_LIBRARY", wv);
    _snwprintf(wv, sizeof wv / sizeof wv[0], L"%ls\\_tk_data", wrt);
    wv[sizeof wv / sizeof wv[0] - 1] = 0;
    SetEnvironmentVariableW(L"TK_LIBRARY", wv);

    _snwprintf(wdll, sizeof wdll / sizeof wdll[0], L"%ls\\python313.dll", wroot);
    wdll[sizeof wdll / sizeof wdll[0] - 1] = 0;
    HMODULE py = LoadLibraryW(wdll);
    if (!py) {
        fatal_msg(L"python313.dll est introuvable ou illisible à côté de l'exécutable.");
        return 1;
    }
    fn_PyPreConfig_InitIsolatedConfig pPreInit = (fn_PyPreConfig_InitIsolatedConfig)(void*)GetProcAddress(py, "PyPreConfig_InitIsolatedConfig");
    fn_Py_PreInitialize pPre = (fn_Py_PreInitialize)(void*)GetProcAddress(py, "Py_PreInitialize");
    fn_PyConfig_InitIsolatedConfig pInit = (fn_PyConfig_InitIsolatedConfig)(void*)GetProcAddress(py, "PyConfig_InitIsolatedConfig");
    fn_PyConfig_SetString pSetStr = (fn_PyConfig_SetString)(void*)GetProcAddress(py, "PyConfig_SetString");
    fn_Py_InitializeFromConfig pInitFrom = (fn_Py_InitializeFromConfig)(void*)GetProcAddress(py, "Py_InitializeFromConfig");
    fn_PyConfig_Clear pClear = (fn_PyConfig_Clear)(void*)GetProcAddress(py, "PyConfig_Clear");
    fn_PyStatus_Exception pExc = (fn_PyStatus_Exception)(void*)GetProcAddress(py, "PyStatus_Exception");
    fn_PySys_SetArgv pSetArgv = (fn_PySys_SetArgv)(void*)GetProcAddress(py, "PySys_SetArgv");
    fn_PyRun_SimpleString pRun = (fn_PyRun_SimpleString)(void*)GetProcAddress(py, "PyRun_SimpleString");
    fn_PyErr_Occurred pErrOcc = (fn_PyErr_Occurred)(void*)GetProcAddress(py, "PyErr_Occurred");
    fn_PyErr_Print pErrPrint = (fn_PyErr_Print)(void*)GetProcAddress(py, "PyErr_Print");
    fn_Py_Finalize pFin = (fn_Py_Finalize)(void*)GetProcAddress(py, "Py_Finalize");
    if (!pPreInit || !pPre || !pInit || !pSetStr || !pInitFrom || !pClear || !pExc || !pSetArgv || !pRun || !pErrOcc || !pErrPrint || !pFin) {
        fatal_msg(L"python313.dll est incomplet ou endommagé.");
        return 1;
    }

    /* Mode isolé + UTF-8 : ignore PYTHONPATH/PYTHONHOME du PC et empêche tout UnicodeEncodeError sur Windows Single Language. */
    PyPreConfig pre;
    pPreInit(&pre);
    pre.utf8_mode = 1;
    PyStatus pst = pPre(&pre);
    if (pExc(pst)) {
        fatal_msg(L"Échec de la pré-initialisation de Python.");
        return 1;
    }

    PyConfig cfg;
    pInit(&cfg);
    cfg.pathconfig_warnings = 0;
    pSetStr(&cfg, &cfg.program_name, wexe);   /* sys.executable = cet exe */
    pSetStr(&cfg, &cfg.home, wrt);             /* préfixe = runtime\ : sys.path contiendra runtime\DLLs et runtime\Lib */
    PyStatus st = pInitFrom(&cfg);
    pClear(&cfg);
    if (pExc(st)) {
        fatal_msg(L"Échec de l'initialisation de Python : le dossier runtime\\ est incomplet ou endommagé.");
        return 1;
    }

    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (wargv) { pSetArgv(argc, wargv); LocalFree(wargv); }

    /* Le code du lanceur se comporte comme un exécutable figé : HERE = <exe>\launcher, ROOT = <exe>. */
    _snwprintf(wscript, sizeof wscript / sizeof wscript[0], L"%ls\\launcher\\pbr_launcher.pyw", wroot);
    wscript[sizeof wscript / sizeof wscript[0] - 1] = 0;
    if (GetFileAttributesW(wscript) == INVALID_FILE_ATTRIBUTES) {
        fatal_msg(L"launcher\\pbr_launcher.pyw est introuvable à côté de l'exécutable.");
        pFin();
        return 1;
    }
    /* Passage du chemin par sys.executable (déjà en Unicode, aucun échappement fragile de guillemets). */
    int rc = pRun(
        "import os, sys, runpy\n"
        "sys.frozen = True\n"
        "runpy.run_path(os.path.join(os.path.dirname(sys.executable), 'launcher', 'pbr_launcher.pyw'), run_name='__main__')\n"
    );
    if (rc != 0 && pErrOcc())
        pErrPrint();
    pFin();
    return rc != 0 ? 1 : 0;
}
