/* PBR-Launcher.exe : lanceur natif minimal qui embarque CPython et exécute launcher\pbr_launcher.pyw.
 *
 * Remplace le chargeur PyInstaller : les exe PyInstaller (même avec un chargeur recompilé, même en mode
 * dossier) sont signalés par des moteurs heuristiques (Bkav Pro W32.Malware, Panda Trj/GdSda). Ici l'exe
 * est un simple programme Win32 compilé avec MinGW : il charge python313.dll depuis son dossier par
 * LoadLibrary (chargement dynamique : AUCUN import python3x.dll dans la table d'imports, trait qui fait
 * surgir l'heuristique ESET Win64/GenKryptik sur les exe "embarquant Python"), puis lance le script.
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

/* python313.dll chargée dynamiquement : signatures des fonctions utilisées (Python.h fournit les types). */
typedef void (*fn_PyConfig_InitPythonConfig)(PyConfig*);
typedef PyStatus (*fn_PyConfig_SetString)(PyConfig*, wchar_t**, const wchar_t*);
typedef PyStatus (*fn_Py_InitializeFromConfig)(PyConfig*);
typedef void (*fn_PyConfig_Clear)(PyConfig*);
typedef int (*fn_PyStatus_Exception)(PyStatus);
typedef void (*fn_PySys_SetArgv)(int, wchar_t**);
typedef int (*fn_PyRun_SimpleString)(const char*);
typedef PyObject* (*fn_PyErr_Occurred)(void);
typedef void (*fn_PyErr_Print)(void);
typedef void (*fn_Py_Finalize)(void);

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

    HMODULE py = LoadLibraryA("python313.dll");
    if (!py) {

        MessageBoxA(NULL, "python313.dll est introuvable à côté de l'exécutable.", "PBR-Launcher", MB_ICONERROR | MB_OK);
        return 1;
    }
    fn_PyConfig_InitPythonConfig pInit = (fn_PyConfig_InitPythonConfig)GetProcAddress(py, "PyConfig_InitPythonConfig");
    fn_PyConfig_SetString pSetStr = (fn_PyConfig_SetString)GetProcAddress(py, "PyConfig_SetString");
    fn_Py_InitializeFromConfig pInitFrom = (fn_Py_InitializeFromConfig)GetProcAddress(py, "Py_InitializeFromConfig");
    fn_PyConfig_Clear pClear = (fn_PyConfig_Clear)GetProcAddress(py, "PyConfig_Clear");
    fn_PyStatus_Exception pExc = (fn_PyStatus_Exception)GetProcAddress(py, "PyStatus_Exception");
    fn_PySys_SetArgv pSetArgv = (fn_PySys_SetArgv)GetProcAddress(py, "PySys_SetArgv");
    fn_PyRun_SimpleString pRun = (fn_PyRun_SimpleString)GetProcAddress(py, "PyRun_SimpleString");
    fn_PyErr_Occurred pErrOcc = (fn_PyErr_Occurred)GetProcAddress(py, "PyErr_Occurred");
    fn_PyErr_Print pErrPrint = (fn_PyErr_Print)GetProcAddress(py, "PyErr_Print");
    fn_Py_Finalize pFin = (fn_Py_Finalize)GetProcAddress(py, "Py_Finalize");
    if (!pInit || !pSetStr || !pInitFrom || !pClear || !pExc || !pSetArgv || !pRun || !pErrOcc || !pErrPrint || !pFin) {

        MessageBoxA(NULL, "python313.dll est incomplet ou endommagé.", "PBR-Launcher", MB_ICONERROR | MB_OK);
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

        MessageBoxA(NULL, "Échec de l'initialisation de Python : le dossier runtime\\ est incomplet ou endommagé.", "PBR-Launcher", MB_ICONERROR | MB_OK);
        return 1;
    }

    int argc = 0;
    LPWSTR* wargv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (wargv) { pSetArgv(argc, wargv); LocalFree(wargv); }

    /* Le code du lanceur se comporte comme un exécutable figé : HERE = <exe>\launcher, ROOT = <exe>. */
    char script[MAX_PATH];
    snprintf(script, sizeof script, "%s\\launcher\\pbr_launcher.pyw", root);
    if (GetFileAttributesA(script) == INVALID_FILE_ATTRIBUTES) {

        MessageBoxA(NULL, "launcher\\pbr_launcher.pyw est introuvable à côté de l'exécutable.", "PBR-Launcher", MB_ICONERROR | MB_OK);
        pFin();
        return 1;
    }
    char run[2 * MAX_PATH + 128];
    snprintf(run, sizeof run,
             "import sys, runpy\n"
             "sys.frozen = True\n"
             "runpy.run_path(r'%s', run_name='__main__')\n", script);
    int rc = pRun(run);
    if (rc != 0 && pErrOcc())
        pErrPrint();
    pFin();
    return rc != 0 ? 1 : 0;
}
