"""Push CarrionFeast source to GitHub via Contents API using the token stored
in Windows Credential Manager. Avoids GCM's interactive GUI and git's schannel
flakiness on this machine."""
import ctypes
import ctypes.wintypes as w
import base64
import json
import os
import pathlib
import time
import urllib.error
import urllib.request

ROOT = pathlib.Path(__file__).resolve().parent.parent
OWNER = "headoffundefined58-arch"
REPO = "SkyrimDecomposers"
API = "https://api.github.com"


class CREDENTIAL(ctypes.Structure):
    _fields_ = [
        ("Flags", w.DWORD), ("Type", w.DWORD),
        ("TargetName", w.LPWSTR), ("Comment", w.LPWSTR),
        ("LastWritten", w.FILETIME), ("CredentialBlobSize", w.DWORD),
        ("CredentialBlob", ctypes.POINTER(w.BYTE)), ("Persist", w.DWORD),
        ("AttributeCount", w.DWORD), ("Attributes", ctypes.c_void_p),
        ("TargetAlias", w.LPWSTR), ("UserName", w.LPWSTR),
    ]


def get_token():
    adv = ctypes.WinDLL("advapi32", use_last_error=True)
    adv.CredReadW.argtypes = [w.LPCWSTR, w.DWORD, w.DWORD, ctypes.POINTER(ctypes.POINTER(CREDENTIAL))]
    adv.CredReadW.restype = w.BOOL
    p = ctypes.POINTER(CREDENTIAL)()
    if not adv.CredReadW("git:https://github.com", 1, 0, ctypes.byref(p)) or not p:
        raise RuntimeError("no GitHub credential in Credential Manager")
    blob = ctypes.string_at(p.contents.CredentialBlob, p.contents.CredentialBlobSize)
    adv.CredFree.argtypes = [ctypes.c_void_p]
    adv.CredFree(p)
    return blob.decode("utf-16le")


TOKEN = get_token()
HEADERS = {
    "Authorization": f"Bearer {TOKEN}",
    "User-Agent": "carrionfeast-push",
    "Accept": "application/vnd.github+json",
    "X-GitHub-Api-Version": "2022-11-28",
}


def api(path, method="GET", data=None, retries=3):
    url = f"{API}{path}"
    body = json.dumps(data).encode() if data is not None else None
    req = urllib.request.Request(url, data=body, method=method, headers=HEADERS)
    for attempt in range(retries):
        try:
            with urllib.request.urlopen(req, timeout=40) as resp:
                return json.load(resp)
        except urllib.error.HTTPError as e:
            if e.code in (429, 500, 502, 503) and attempt < retries - 1:
                time.sleep(2 * (attempt + 1))
                continue
            raise
        except Exception:
            if attempt < retries - 1:
                time.sleep(2 * (attempt + 1))
                continue
            raise


def ensure_repo():
    try:
        return api(f"/repos/{OWNER}/{REPO}")
    except urllib.error.HTTPError as e:
        if e.code != 404:
            raise
    print(f"Creating repo {OWNER}/{REPO} ...")
    return api("/user/repos", "POST", {
        "name": REPO,
        "description": "CarrionFeast - immersive kill/carrion ecology SKSE plugin for Skyrim SE/AE",
        "private": False,
        "auto_init": True,
        "license": "mit",
    })


def list_tracked():
    files = []
    for rel in [
        "CMakeLists.txt",
        "README.md",
        "src/PCH.h", "src/Common.h", "src/Settings.h", "src/Settings.cpp",
        "src/MCGoreForms.h", "src/GoreScanner.h", "src/GoreScanner.cpp",
        "src/DietTable.h", "src/DietTable.cpp",
        "src/FeedingAnimator.h", "src/FeedingAnimator.cpp",
        "src/RemainsStore.h", "src/main.cpp",
        "config/SkyrimDecomposers.ini",
        ".github/workflows/build.yml",
        "scripts/check_plugin_dll.py", "scripts/list_dependencies.py", "scripts/push.py",
    ]:
        p = ROOT / rel
        if p.exists():
            files.append((rel, p))
        else:
            print(f"  WARN missing: {rel}")
    return files


def push_file(rel, path):
    content = base64.b64encode(path.read_bytes()).decode()
    endpoint = f"/repos/{OWNER}/{REPO}/contents/{rel}"
    payload = {
        "message": f"Add {rel}",
        "content": content,
        "branch": "main",
    }
    try:
        existing = api(f"{endpoint}?ref=main")
        payload["sha"] = existing["sha"]
        payload["message"] = f"Update {rel}"
    except urllib.error.HTTPError as e:
        if e.code != 404:
            raise
    api(endpoint, "PUT", payload)
    print(f"  pushed {rel} ({path.stat().st_size} bytes)")


def main():
    ensure_repo()
    # wait for auto-init commit to settle before pushing files
    time.sleep(2)
    for rel, path in list_tracked():
        push_file(rel, path)
    print("DONE - all source files pushed to main")
    print(f"Repo: https://github.com/{OWNER}/{REPO}")


if __name__ == "__main__":
    main()
