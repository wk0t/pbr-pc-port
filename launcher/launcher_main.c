/* PBR-Launcher.exe : lanceur natif minimal qui embarque CPython et exécute launcher\pbr_launcher.pyw.
 *
 * Remplace le chargeur PyInstaller : les exe PyInstaller (même avec un chargeur recompilé, même en mode
 * dossier) sont signalés par des moteurs heuristiques (Bkav Pro W32.Malware, Panda Trj/GdSda). Ici l'exe
 * est un simple programme Win32 compilé avec MinGW : il charge python313.dll depuis runtime\ (SetDllDirectory
 * + import différé), puis lance le script Python du paquet. Aucun contenu du jeu n'est inclus.
 *
 * Disposition attendue à côté de l'exe :
 *   python313.dll                VCRUNTIME140.dll  ucrtbase.dll   (dépendances, à la racine comme python.exe)
 *   runtime\DLLs\*.pyd + DLL de support (libcrypto/libssl/libffi/zlib1, tcl86t/tk86t)
 *   runtime\Lib\ (bibliothèque standard)   runtime\_tcl_data  runtime\_tk_data  runtime\tcl8
 *   launcher\pbr_launcher.pyw    recomp\  ...              (contenu normal du paquet)
 */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>

static void dir_of(const char* path, char* out, size_t n) {
    strncpy(out, path, n - 1);
    out[n - 1] = 0;
    char* s = strrchr(out, '\\');
    if (s) *s = 0; else out[0] = 0;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE hPrev, LPSTR lpCmdLine, int nCmdShow) {
    (void)hInst; (void)hPrev; (void)lpCmdLine; (void)nCmdShow;
    char exe[MAX_PATH], root[MAX_PATH], rt[MAX_PATH], v[MAX_PATH];
    GetModuleFileNameA(NULL, exe, MAX_PATH);
    dir_of(exe, root, sizeof root);
    snprintf(rt, sizeof rt, "%s\\runtime", root);

    /* python313.dll est à côté de l'exe (comme python.exe) ; préfixe Python = runtime\. */
    /* Tcl/Tk trouvent leurs scripts par ces variables (même disposition que le paquet PyInstaller). */
    snprintf(v, sizeof v, "%s\\_tcl_data", rt); SetEnvironmentVariableA("TCL_LIBRARY", v);
    snprintf(v, sizeof v, "%s\\_tk_data", rt);  SetEnvironmentVariableA("TK_LIBRARY", v);

    wchar_t wexe[MAX_PATH], wrt[MAX_PATH];
    MultiByteToWideChar(CP_UTF8, 0, exe, -1, wexe, MAX_PATH);
    MultiByteToWideChar(CP_UTF8, 0, rt, -1, wrt, MAX_PATH);

    PyConfig cfg;
    PyConfig_InitPythonConfig(&cfg);
    cfg.pathconfig_warnings = 0;
    PyConfig_SetString(&cfg, &cfg.program_name, wexe);   /* sys.executable = cet exe */
    PyConfig_SetString(&cfg, &cfg.home, wrt);             /* préfixe = runtime\ : sys.path contiendra runtime\DLLs et runtime\Lib */
    PyStatus st = Py_InitializeFromConfig(&cfg);
    PyConfig_Clear(&cfg);
    if (PyStatus_Exception(st)) {
        MessageBoxA(NULL, "Échec de l'initialisation de Python : le dossier runtime\\ est incomplet ou endommagé.", "PBR-Launcher", MB_ICONERROR | MB_OK);
        return 1;
    }

    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (wargv) { PySys_SetArgv(argc, wargv); LocalFree(wargv); }

    /* Le code du lanceur se comporte comme un exécutable figé : HERE = <exe>\launcher, ROOT = <exe>. */
    char script[MAX_PATH];
    snprintf(script, sizeof script, "%s\\launcher\\pbr_launcher.pyw", root);
    if (GetFileAttributesA(script) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxA(NULL, "launcher\\pbr_launcher.pyw est introuvable à côté de l'exécutable.", "PBR-Launcher", MB_ICONERROR | MB_OK);
        Py_Finalize();
        return 1;
    }
    char run[2 * MAX_PATH + 128];
    snprintf(run, sizeof run,
             "import sys, runpy\n"
             "sys.frozen = True\n"
             "runpy.run_path(r'%s', run_name='__main__')\n", script);
    int rc = PyRun_SimpleString(run);
    if (rc != 0 && PyErr_Occurred())
        PyErr_Print();
    Py_Finalize();
    return rc != 0 ? 1 : 0;
}
