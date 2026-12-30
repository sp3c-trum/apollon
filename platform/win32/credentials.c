#include "platform/credentials.h"

#include <windows.h>

#include <wincred.h>

#include <glib.h>
#include <string.h>

static int map_error(DWORD code)
{
    switch (code) {
    case ERROR_NOT_FOUND:
        return PLATFORM_ERR_NOT_FOUND;
    case ERROR_INVALID_PARAMETER:
    case ERROR_INVALID_FLAGS:
        return PLATFORM_ERR_INVAL;
    default:
        return PLATFORM_ERR_IO;
    }
}

static wchar_t *wide(const char *text)
{
    return (wchar_t *)g_utf8_to_utf16(text, -1, NULL, NULL, NULL);
}

int platform_credentials_set(const char *name, const char *secret)
{
    if (name == NULL || name[0] == '\0' || secret == NULL || secret[0] == '\0' ||
        strlen(secret) > CRED_MAX_CREDENTIAL_BLOB_SIZE)
        return PLATFORM_ERR_INVAL;
    if (!g_utf8_validate(secret, -1, NULL))
        return PLATFORM_ERR_ENCODING;
    wchar_t *target = wide(name);
    if (target == NULL)
        return PLATFORM_ERR_ENCODING;
    wchar_t user[] = L"apollon";
    CREDENTIALW cred = {
        .Type = CRED_TYPE_GENERIC,
        .TargetName = target,
        .CredentialBlobSize = (DWORD)strlen(secret),
        .CredentialBlob = (LPBYTE)secret, /* tylko czytane */
        .Persist = CRED_PERSIST_LOCAL_MACHINE,
        .UserName = user,
    };
    const int rc = CredWriteW(&cred, 0) ? PLATFORM_OK : map_error(GetLastError());
    g_free(target);
    return rc;
}

int platform_credentials_get(const char *name, char **secret)
{
    if (secret == NULL)
        return PLATFORM_ERR_INVAL;
    *secret = NULL;
    if (name == NULL || name[0] == '\0')
        return PLATFORM_ERR_INVAL;
    wchar_t *target = wide(name);
    if (target == NULL)
        return PLATFORM_ERR_ENCODING;
    PCREDENTIALW cred = NULL;
    int rc =
        CredReadW(target, CRED_TYPE_GENERIC, 0, &cred) ? PLATFORM_OK : map_error(GetLastError());
    g_free(target);
    if (rc != PLATFORM_OK)
        return rc;
    /* Wpis mógł powstać poza apollonem: treść nie musi być naszym UTF-8. */
    char *text = g_malloc0((gsize)cred->CredentialBlobSize + 1);
    memcpy(text, cred->CredentialBlob, cred->CredentialBlobSize);
    SecureZeroMemory(cred->CredentialBlob, cred->CredentialBlobSize);
    if (text[0] == '\0' || !g_utf8_validate(text, (gssize)cred->CredentialBlobSize, NULL)) {
        platform_credentials_free(text);
        text = NULL;
        rc = PLATFORM_ERR_ENCODING;
    }
    CredFree(cred);
    *secret = text;
    return rc;
}

int platform_credentials_delete(const char *name)
{
    if (name == NULL || name[0] == '\0')
        return PLATFORM_ERR_INVAL;
    wchar_t *target = wide(name);
    if (target == NULL)
        return PLATFORM_ERR_ENCODING;
    const int rc =
        CredDeleteW(target, CRED_TYPE_GENERIC, 0) ? PLATFORM_OK : map_error(GetLastError());
    g_free(target);
    return rc;
}

void platform_credentials_free(char *secret)
{
    if (secret == NULL)
        return;
    SecureZeroMemory(secret, strlen(secret));
    g_free(secret);
}
