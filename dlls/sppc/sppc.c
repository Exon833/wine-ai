/*
 *
 * Copyright 2008 Alistair Leslie-Hughes
 *
 * This library is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Lesser General Public
 * License as published by the Free Software Foundation; either
 * version 2.1 of the License, or (at your option) any later version.
 *
 * This library is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this library; if not, write to the Free Software
 * Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA
 */

/*
 * This implementation stores and reports licences only. It never grants rights, never
 * computes authentication results, and never reports a licensed, genuine or grace state.
 */

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "ntstatus.h"
#define WIN32_NO_STATUS
#include "windef.h"
#include "winbase.h"
#include "winnls.h"
#include "winternl.h"
#include "wine/debug.h"
#include "wine/list.h"

#include "slpublic.h"
#include "slerror.h"

WINE_DEFAULT_DEBUG_CHANNEL(slc);

/* Licence store: every licence file (XrML, UTF-8) installed with SLInstallLicense is kept as
 * %ProgramData%\Microsoft\Windows\SoftwareProtectionPlatform\{file id}.xrm-ms and the queries
 * are answered from the <tm:infoStr name="..."> entries of those files. Nothing is ever granted:
 * there is no product key store, so every installed SKU stays unlicensed. */
static const WCHAR store_directory_template[] = L"%ProgramData%\\Microsoft\\Windows\\SoftwareProtectionPlatform";

struct licence_file
{
    struct list entry;
    SLID file_id;   /* licenseId of the first r:license in the file */
    UINT size;
    char *text;     /* the licence blob, NUL-terminated */
};

/* shortcut: the store is read once per process, so licences installed by another running
 * process are only seen after a restart; re-scan the directory if that ever matters. */
static struct list licence_files = LIST_INIT(licence_files);
static BOOL store_loaded;
static CRITICAL_SECTION store_section;
static CRITICAL_SECTION_DEBUG store_section_debug =
{
    0, 0, &store_section,
    { &store_section_debug.ProcessLocksList, &store_section_debug.ProcessLocksList },
      0, 0, { (DWORD_PTR)(__FILE__ ": store_section") }
};
static CRITICAL_SECTION store_section = { &store_section_debug, -1, 0, 0, 0, 0 };

/* text that names each kind of id in a licence, directly followed by the "{guid}" */
static const char *const id_markers[] =
{
    [SL_ID_APPLICATION] = "name=\"applicationId\">",
    [SL_ID_PRODUCT_SKU] = "name=\"productSkuId\">",
    [SL_ID_LICENSE]     = "licenseId=\"",
};

static BOOL guid_from_text(const char *text, SLID *id)
{
    WCHAR buffer[39];
    UNICODE_STRING string = { 0, sizeof(buffer), buffer };
    int i;

    for (i = 0; i < 38 && text[i]; i++) buffer[i] = (unsigned char)text[i];
    buffer[i] = 0;
    string.Length = i * sizeof(WCHAR);
    return !RtlGUIDFromString(&string, id);
}

/* finds the next id after marker; returns the text following it, or NULL */
static const char *next_id(const char *text, const char *marker, SLID *id)
{
    while ((text = strstr(text, marker)))
    {
        text += strlen(marker);
        if (guid_from_text(text, id)) return text;
    }
    return NULL;
}

static const char *find_id(const char *text, const char *marker, const SLID *wanted)
{
    SLID id;

    while ((text = next_id(text, marker, &id)))
        if (IsEqualGUID(&id, wanted)) return text;
    return NULL;
}

static BOOL get_store_directory(WCHAR *path, DWORD size)
{
    DWORD length = ExpandEnvironmentStringsW(store_directory_template, path, size);
    return length && length <= size && path[0] != '%';
}

static BOOL get_licence_path(const SLID *file_id, WCHAR *path)
{
    if (!get_store_directory(path, MAX_PATH - 48)) return FALSE;
    swprintf(path + wcslen(path), 48, L"\\%hs.xrm-ms", wine_dbgstr_guid(file_id));
    return TRUE;
}

/* takes ownership of text */
static struct licence_file *add_licence_file(char *text, UINT size)
{
    struct licence_file *file;
    SLID file_id;

    if (!next_id(text, id_markers[SL_ID_LICENSE], &file_id) || !(file = malloc(sizeof(*file))))
    {
        free(text);
        return NULL;
    }
    file->file_id = file_id;
    file->size = size;
    file->text = text;
    list_add_tail(&licence_files, &file->entry);
    return file;
}

static char *copy_blob(const BYTE *blob, UINT size)
{
    char *text = malloc(size + 1);

    if (!text) return NULL;
    memcpy(text, blob, size);
    text[size] = 0;
    return text;
}

static void load_store(void)
{
    WCHAR directory[MAX_PATH], path[MAX_PATH];
    WIN32_FIND_DATAW data;
    HANDLE find, file;
    DWORD size, read;
    char *text;

    if (store_loaded) return;
    store_loaded = TRUE;
    if (!get_store_directory(directory, MAX_PATH - 48)) return;
    swprintf(path, MAX_PATH, L"%s\\*.xrm-ms", directory);
    if ((find = FindFirstFileW(path, &data)) == INVALID_HANDLE_VALUE) return;
    do
    {
        swprintf(path, MAX_PATH, L"%s\\%s", directory, data.cFileName);
        file = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (file == INVALID_HANDLE_VALUE) continue;
        size = GetFileSize(file, NULL);
        if ((text = malloc(size + 1)) && ReadFile(file, text, size, &read, NULL) && read == size)
        {
            text[size] = 0;
            if (!add_licence_file(text, size)) WARN("ignoring %s\n", debugstr_w(path));
        }
        else free(text);
        CloseHandle(file);
    } while (FindNextFileW(find, &data));
    FindClose(find);
    TRACE("loaded %u licence files from %s\n", list_count(&licence_files), debugstr_w(directory));
}

static struct licence_file *find_licence_file(const SLID *file_id)
{
    struct licence_file *file;

    LIST_FOR_EACH_ENTRY(file, &licence_files, struct licence_file, entry)
        if (IsEqualGUID(&file->file_id, file_id)) return file;
    return NULL;
}

static BOOL file_matches(const struct licence_file *file, SLIDTYPE type, const SLID *id)
{
    switch (type)
    {
    case SL_ID_APPLICATION:
    case SL_ID_PRODUCT_SKU:
        return !id || find_id(file->text, id_markers[type], id);
    case SL_ID_LICENSE:
        return id && find_id(file->text, id_markers[type], id);
    case SL_ID_LICENSE_FILE:
        return id && IsEqualGUID(&file->file_id, id);
    case SL_ID_ALL_LICENSES:
    case SL_ID_ALL_LICENSE_FILES:
        return TRUE;
    default:
        return FALSE;
    }
}

static BOOL add_unique_id(SLID **ids, UINT *count, const SLID *id)
{
    SLID *new_ids;
    UINT i;

    for (i = 0; i < *count; i++) if (IsEqualGUID(&(*ids)[i], id)) return TRUE;
    new_ids = *ids ? LocalReAlloc(*ids, (*count + 1) * sizeof(SLID), LMEM_MOVEABLE)
                   : LocalAlloc(LMEM_FIXED, sizeof(SLID));
    if (!new_ids) return FALSE;
    new_ids[(*count)++] = *id;
    *ids = new_ids;
    return TRUE;
}

/* collects the ids of return_type from every licence file that matches the query;
 * the caller holds store_section */
static HRESULT collect_ids(SLIDTYPE query_type, const SLID *query_id, SLIDTYPE return_type,
                           UINT *count, SLID **ids)
{
    struct licence_file *file;
    const char *text;
    SLID id;

    *count = 0;
    *ids = NULL;
    if (return_type == SL_ID_ALL_LICENSES) return_type = SL_ID_LICENSE;
    load_store();
    LIST_FOR_EACH_ENTRY(file, &licence_files, struct licence_file, entry)
    {
        if (!file_matches(file, query_type, query_id)) continue;
        if (return_type == SL_ID_LICENSE_FILE || return_type == SL_ID_ALL_LICENSE_FILES)
        {
            if (!add_unique_id(ids, count, &file->file_id)) goto out_of_memory;
            continue;
        }
        if (return_type > SL_ID_LICENSE || !id_markers[return_type]) continue; /* no product keys */
        for (text = file->text; (text = next_id(text, id_markers[return_type], &id));)
            if (!add_unique_id(ids, count, &id)) goto out_of_memory;
    }
    return S_OK;

out_of_memory:
    LocalFree(*ids);
    *ids = NULL;
    *count = 0;
    return E_OUTOFMEMORY;
}

/* the installed SKUs of an application and/or a SKU id */
static HRESULT collect_skus(const SLID *app, const SLID *sku, UINT *count, SLID **skus)
{
    HRESULT hr = app ? collect_ids(SL_ID_APPLICATION, app, SL_ID_PRODUCT_SKU, count, skus)
                     : collect_ids(SL_ID_PRODUCT_SKU, sku, SL_ID_PRODUCT_SKU, count, skus);
    UINT i;

    if (FAILED(hr) || !app || !sku) return hr;
    for (i = 0; i < *count; i++)
    {
        if (!IsEqualGUID(&(*skus)[i], sku)) continue;
        (*skus)[0] = *sku;
        *count = 1;
        return S_OK;
    }
    *count = 0;
    return S_OK;
}

/* text of the element named by marker (an attribute or tag start) that follows start */
static const char *find_value(const char *start, const char *marker, int *length)
{
    const char *value, *end;

    if (!(value = strstr(start, marker)) || !(value = strchr(value + strlen(marker), '>'))) return NULL;
    value++;
    if (!(end = strchr(value, '<'))) return NULL;
    *length = end - value;
    return value;
}

/* shortcut: XML character references in values are returned as written; unescape them if a
 * caller ever needs such a value. */
static HRESULT return_string(const char *text, int length, SLDATATYPE *type, UINT *size, BYTE **data)
{
    int count = MultiByteToWideChar(CP_UTF8, 0, text, length, NULL, 0) + 1;
    WCHAR *string = LocalAlloc(LMEM_FIXED, count * sizeof(WCHAR));

    if (!string) return E_OUTOFMEMORY;
    MultiByteToWideChar(CP_UTF8, 0, text, length, string, count);
    string[count - 1] = 0;
    if (type) *type = SL_DATA_SZ;
    *size = count * sizeof(WCHAR);
    *data = (BYTE *)string;
    return S_OK;
}

/* looks up value_name (or the licence field documented under that name) after start */
static HRESULT return_info_value(const char *start, const WCHAR *value_name, const WCHAR *const *aliases,
                                 SLDATATYPE *type, UINT *size, BYTE **data)
{
    char marker[160];
    const char *value;
    int length, i;

    for (i = 0; aliases[i]; i += 2)
        if (!wcscmp(value_name, aliases[i])) break;
    if (aliases[i] && !aliases[i + 1][0]) strcpy(marker, "<r:title");
    else sprintf(marker, "name=\"%.140ls\"", aliases[i] ? aliases[i + 1] : value_name);
    if (!(value = find_value(start, marker, &length))) return SL_E_VALUE_NOT_FOUND;
    return return_string(value, length, type, size, data);
}

static HRESULT clear_value(SLDATATYPE *type, UINT *size, BYTE **data, HRESULT hr)
{
    if (type) *type = SL_DATA_NONE;
    if (size) *size = 0;
    if (data) *data = NULL;
    return hr;
}

/* an SLOpen handle remembers its last SLConsumeRight call */
struct sl_context
{
    BOOL consumed;
    SLID app;
    SLID product;
    BOOL has_product;
};

HRESULT WINAPI SLGetLicensingStatusInformation(HSLC handle, const SLID *app, const SLID *product,
                                               LPCWSTR name, UINT *count, SL_LICENSING_STATUS **status)
{
    struct sl_context *context = handle;
    SLID *skus;
    HRESULT hr;
    UINT i;

    TRACE("(%p %s %s %s %p %p)\n", handle, debugstr_guid(app), debugstr_guid(product), debugstr_w(name), count, status);

    if (!count || !status) return E_INVALIDARG;
    if (!app && !product)
    {
        /* the result of the previous consumption: the statuses of the SKUs it evaluated */
        if (!context || !context->consumed) return SL_E_RIGHT_NOT_CONSUMED;
        app = &context->app;
        if (context->has_product) product = &context->product;
    }

    EnterCriticalSection(&store_section);
    hr = collect_skus(app, product, count, &skus);
    LeaveCriticalSection(&store_section);
    if (FAILED(hr)) return hr;

    *status = NULL;
    if (*count && !(*status = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, *count * sizeof(**status))))
        hr = E_OUTOFMEMORY;
    for (i = 0; *status && i < *count; i++)
    {
        (*status)[i].SkuId = skus[i];
        (*status)[i].eStatus = SL_LICENSING_STATUS_UNLICENSED;
        (*status)[i].hrReason = SL_E_PKEY_NOT_INSTALLED;
    }
    LocalFree(skus);
    TRACE("%u unlicensed SKUs\n", *count);
    return hr;
}

HRESULT WINAPI SLConsumeRight(HSLC handle, const SLID *app, const SLID *product, PCWSTR right, PVOID reserved)
{
    struct sl_context *context = handle;
    UINT count;
    SLID *skus;
    HRESULT hr;

    TRACE("(%p %s %s %s %p)\n", handle, debugstr_guid(app), debugstr_guid(product), debugstr_w(right), reserved);

    if (!handle || !app) return E_INVALIDARG;
    context->app = *app;
    if ((context->has_product = !!product)) context->product = *product;
    EnterCriticalSection(&store_section);
    hr = collect_skus(app, product, &count, &skus);
    LeaveCriticalSection(&store_section);
    if (FAILED(hr)) return hr;
    LocalFree(skus);
    if (!(context->consumed = count > 0)) return SL_E_PRODUCT_SKU_NOT_INSTALLED;
    FIXME("no product keys, right not granted\n");
    return SL_E_RIGHT_NOT_GRANTED;
}

HRESULT WINAPI SLOpen(HSLC *handle)
{
    TRACE("(%p)\n", handle );

    if (!handle)
        return E_INVALIDARG;

    if (!(*handle = calloc(1, sizeof(struct sl_context)))) return E_OUTOFMEMORY;
    return S_OK;
}

HRESULT WINAPI SLClose(HSLC handle)
{
    TRACE("(%p)\n", handle );

    free(handle);
    return S_OK;
}

HRESULT WINAPI SLPersistApplicationPolicies(const SLID *app, const SLID *product, DWORD flags)
{
    FIXME("(%s,%s,%lx) stub\n", wine_dbgstr_guid(app), wine_dbgstr_guid(product), flags);

    if (!app)
        return E_INVALIDARG;

    return S_OK;
}

HRESULT WINAPI SLInstallLicense(HSLC handle, UINT size, const BYTE *blob, SLID *file_id)
{
    WCHAR directory[MAX_PATH], path[MAX_PATH];
    struct licence_file *old_file;
    HANDLE file;
    DWORD written;
    HRESULT hr = S_OK;
    char *text;

    TRACE("(%p %u %p %p)\n", handle, size, blob, file_id);

    if (!blob || !size || !file_id) return E_INVALIDARG;
    if (!(text = copy_blob(blob, size))) return E_OUTOFMEMORY;
    /* shortcut: only UTF-8 licences (what installers ship as .xrm-ms) are understood */
    if (!next_id(text, id_markers[SL_ID_LICENSE], file_id))
    {
        free(text);
        return SL_E_INVALID_LICENSE;
    }
    if (!get_store_directory(directory, MAX_PATH) || !get_licence_path(file_id, path))
    {
        free(text);
        return E_FAIL;
    }

    EnterCriticalSection(&store_section);
    load_store();
    CreateDirectoryW(directory, NULL);
    file = CreateFileW(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (file == INVALID_HANDLE_VALUE || !WriteFile(file, blob, size, &written, NULL))
        hr = HRESULT_FROM_WIN32(GetLastError());
    if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
    if (FAILED(hr))
        free(text);
    else
    {
        /* reinstalling a licence file replaces the old copy */
        if ((old_file = find_licence_file(file_id)))
        {
            list_remove(&old_file->entry);
            free(old_file->text);
            free(old_file);
        }
        if (!add_licence_file(text, size)) hr = E_OUTOFMEMORY;
    }
    LeaveCriticalSection(&store_section);
    TRACE("file id %s, hr %#lx\n", debugstr_guid(file_id), hr);
    return hr;
}

HRESULT WINAPI SLUninstallLicense(HSLC handle, const SLID *file_id)
{
    struct licence_file *file;
    WCHAR path[MAX_PATH];
    HRESULT hr = S_OK;

    TRACE("(%p %s)\n", handle, debugstr_guid(file_id));

    if (!file_id) return E_INVALIDARG;
    EnterCriticalSection(&store_section);
    load_store();
    if (!(file = find_licence_file(file_id)))
        hr = SL_E_LICENSE_FILE_NOT_INSTALLED;
    else if (get_licence_path(file_id, path) && !DeleteFileW(path) && GetLastError() != ERROR_FILE_NOT_FOUND)
        hr = HRESULT_FROM_WIN32(GetLastError());
    else
    {
        list_remove(&file->entry);
        free(file->text);
        free(file);
    }
    LeaveCriticalSection(&store_section);
    return hr;
}

HRESULT WINAPI SLGetLicense(HSLC handle, const SLID *file_id, UINT *size, PBYTE *data)
{
    struct licence_file *file;
    HRESULT hr = SL_E_LICENSE_FILE_NOT_INSTALLED;

    TRACE("(%p %s %p %p)\n", handle, debugstr_guid(file_id), size, data);

    if (!file_id || !size || !data) return E_INVALIDARG;
    EnterCriticalSection(&store_section);
    load_store();
    if ((file = find_licence_file(file_id)))
    {
        hr = E_OUTOFMEMORY;
        if ((*data = LocalAlloc(LMEM_FIXED, file->size)))
        {
            memcpy(*data, file->text, file->size);
            *size = file->size;
            hr = S_OK;
        }
    }
    LeaveCriticalSection(&store_section);
    return hr;
}

HRESULT WINAPI SLGetLicenseFileId(HSLC handle, UINT size, const BYTE *blob, SLID *file_id)
{
    HRESULT hr = SL_E_LICENSE_FILE_NOT_INSTALLED;
    char *text;

    TRACE("(%p %u %p %p)\n", handle, size, blob, file_id);

    if (!blob || !size || !file_id) return E_INVALIDARG;
    if (!(text = copy_blob(blob, size))) return E_OUTOFMEMORY;
    if (!next_id(text, id_markers[SL_ID_LICENSE], file_id))
        hr = SL_E_INVALID_LICENSE;
    else
    {
        EnterCriticalSection(&store_section);
        load_store();
        if (find_licence_file(file_id)) hr = S_OK;
        LeaveCriticalSection(&store_section);
    }
    free(text);
    return hr;
}

HRESULT WINAPI SLGetSLIDList(HSLC handle, SLIDTYPE query_type, const SLID *query_id, SLIDTYPE return_type,
                             UINT *count, SLID **ids)
{
    HRESULT hr;

    TRACE("(%p %u %s %u %p %p)\n", handle, query_type, debugstr_guid(query_id), return_type, count, ids);

    if (!count || !ids || query_type >= SL_ID_LAST || return_type >= SL_ID_LAST) return E_INVALIDARG;
    /* application and SKU ids of a licence only come from token activation licences */
    if (query_type == SL_ID_LICENSE && return_type <= SL_ID_PRODUCT_SKU) return SL_E_NOT_SUPPORTED;

    EnterCriticalSection(&store_section);
    hr = collect_ids(query_type, query_id, return_type, count, ids);
    LeaveCriticalSection(&store_section);
    if (SUCCEEDED(hr) && !*count) hr = SL_E_VALUE_NOT_FOUND;
    TRACE("%u ids, hr %#lx\n", *count, hr);
    return hr;
}

HRESULT WINAPI SLGetProductSkuInformation(HSLC handle, const SLID *sku, PCWSTR value_name,
                                          SLDATATYPE *type, UINT *size, PBYTE *data)
{
    static const WCHAR *const aliases[] = { L"Name", L"productName", L"Description", L"productDescription",
                                            L"Author", L"productAuthor", NULL };
    HRESULT hr = SL_E_VALUE_NOT_FOUND;
    struct licence_file *file;

    TRACE("(%p %s %s %p %p %p)\n", handle, debugstr_guid(sku), debugstr_w(value_name), type, size, data);

    if (!sku || !value_name || !size || !data) return E_INVALIDARG;
    clear_value(type, size, data, S_OK);
    EnterCriticalSection(&store_section);
    load_store();
    LIST_FOR_EACH_ENTRY(file, &licence_files, struct licence_file, entry)
    {
        if (!file_matches(file, SL_ID_PRODUCT_SKU, sku)) continue;
        if ((hr = return_info_value(file->text, value_name, aliases, type, size, data)) != SL_E_VALUE_NOT_FOUND) break;
    }
    LeaveCriticalSection(&store_section);
    return hr;
}

HRESULT WINAPI SLGetLicenseInformation(HSLC handle, const SLID *licence_id, PCWSTR value_name,
                                       SLDATATYPE *type, UINT *size, PBYTE *data)
{
    /* an empty alias stands for the licence title */
    static const WCHAR *const aliases[] = { L"Description", L"", L"LicenseType", L"licenseType",
                                            L"Version", L"licenseVersion", NULL };
    HRESULT hr = SL_E_VALUE_NOT_FOUND;
    struct licence_file *file;
    const char *licence;

    TRACE("(%p %s %s %p %p %p)\n", handle, debugstr_guid(licence_id), debugstr_w(value_name), type, size, data);

    if (!licence_id || !value_name || !size || !data) return E_INVALIDARG;
    clear_value(type, size, data, S_OK);
    EnterCriticalSection(&store_section);
    load_store();
    LIST_FOR_EACH_ENTRY(file, &licence_files, struct licence_file, entry)
    {
        if (!(licence = find_id(file->text, id_markers[SL_ID_LICENSE], licence_id))) continue;
        hr = return_info_value(licence, value_name, aliases, type, size, data);
        break;
    }
    LeaveCriticalSection(&store_section);
    return hr;
}

HRESULT WINAPI SLGetApplicationInformation(HSLC handle, const SLID *app, PCWSTR value_name,
                                           SLDATATYPE *type, UINT *size, PBYTE *data)
{
    FIXME("(%p %s %s %p %p %p) no KMS data\n", handle, debugstr_guid(app), debugstr_w(value_name), type, size, data);

    if (!app || !value_name || !size || !data) return E_INVALIDARG;
    return clear_value(type, size, data, SL_E_VALUE_NOT_FOUND);
}

HRESULT WINAPI SLGetServiceInformation(HSLC handle, PCWSTR value_name, SLDATATYPE *type, UINT *size, PBYTE *data)
{
    RTL_OSVERSIONINFOEXW info = { sizeof(info) };
    char version[48];

    TRACE("(%p %s %p %p %p)\n", handle, debugstr_w(value_name), type, size, data);

    if (!value_name || !size || !data) return E_INVALIDARG;
    clear_value(type, size, data, S_OK);
    if (!wcscmp(value_name, L"ActivePlugins"))
    {
        /* the paths of the loaded plug-in DLLs; this service is built in and loads none */
        if (!(*data = LocalAlloc(LMEM_FIXED | LMEM_ZEROINIT, 2 * sizeof(WCHAR)))) return E_OUTOFMEMORY;
        if (type) *type = SL_DATA_MULTI_SZ;
        *size = 2 * sizeof(WCHAR);
        return S_OK;
    }
    if (wcscmp(value_name, L"Version"))
    {
        FIXME("unsupported value %s\n", debugstr_w(value_name));
        return SL_E_VALUE_NOT_FOUND;
    }
    RtlGetVersion(&info);
    sprintf(version, "%lu.%lu.%lu.0", info.dwMajorVersion, info.dwMinorVersion, info.dwBuildNumber);
    return return_string(version, strlen(version), type, size, data);
}

/* policies are only available after a right was consumed, which never happens */
HRESULT WINAPI SLGetPolicyInformation(HSLC handle, PCWSTR value_name, SLDATATYPE *type, UINT *size, PBYTE *data)
{
    TRACE("(%p %s %p %p %p)\n", handle, debugstr_w(value_name), type, size, data);

    if (!value_name || !size || !data) return E_INVALIDARG;
    return clear_value(type, size, data, SL_E_VALUE_NOT_FOUND);
}

/* the policies of a product are those of its consumed licence, so there are none to load */
HRESULT WINAPI SLLoadApplicationPolicies(const SLID *app, const SLID *product, DWORD flags, HSLP *context)
{
    static const char policy_context;

    FIXME("(%s %s %#lx %p) no policies\n", debugstr_guid(app), debugstr_guid(product), flags, context);

    if (!app || !context) return E_INVALIDARG;
    *context = (HSLP)&policy_context;
    return S_OK;
}

HRESULT WINAPI SLUnloadApplicationPolicies(HSLP context, DWORD flags)
{
    TRACE("(%p %#lx)\n", context, flags);
    return S_OK;
}

HRESULT WINAPI SLGetApplicationPolicy(HSLP context, PCWSTR name, SLDATATYPE *type, UINT *size, PBYTE *data)
{
    TRACE("(%p %s %p %p %p)\n", context, debugstr_w(name), type, size, data);

    if (!context || !name || !size || !data) return E_INVALIDARG;
    return clear_value(type, size, data, SL_E_VALUE_NOT_FOUND);
}

/* product keys are never installed */
HRESULT WINAPI SLGetInstalledProductKeyIds(HSLC handle, const SLID *product, UINT *count, SLID **ids)
{
    TRACE("(%p %s %p %p)\n", handle, debugstr_guid(product), count, ids);

    if (!product || !count || !ids) return E_INVALIDARG;
    *count = 0;
    *ids = NULL;
    return S_OK;
}

HRESULT WINAPI SLGetPKeyInformation(HSLC handle, const SLID *pkey, PCWSTR name, SLDATATYPE *type, UINT *size, PBYTE *data)
{
    TRACE("(%p %s %s %p %p %p)\n", handle, debugstr_guid(pkey), debugstr_w(name), type, size, data);

    if (!pkey || !name || !size || !data) return E_INVALIDARG;
    return clear_value(type, size, data, SL_E_PKEY_NOT_INSTALLED);
}

/* nothing validates authentication data, so there is never a result */
HRESULT WINAPI SLSetAuthenticationData(HSLC handle, UINT size, const BYTE *data)
{
    FIXME("(%p %u %p) not validated\n", handle, size, data);
    return S_OK;
}

HRESULT WINAPI SLGetAuthenticationResult(HSLC handle, UINT *size, PBYTE *data)
{
    TRACE("(%p %p %p)\n", handle, size, data);

    if (!size || !data) return E_INVALIDARG;
    return clear_value(NULL, size, data, SL_E_VALUE_NOT_FOUND);
}

HRESULT WINAPI SLGetActiveLicenseInfo(HSLC handle, const SLID *app, UINT *size, PBYTE *data)
{
    TRACE("(%p %s %p %p)\n", handle, debugstr_guid(app), size, data);

    if (!size || !data) return E_INVALIDARG;
    return clear_value(NULL, size, data, SL_E_VALUE_NOT_FOUND);
}

/* licensing state never changes, so registered events are never signaled */
HRESULT WINAPI SLRegisterEvent(HSLC handle, PCWSTR name, const SLID *app, HANDLE event)
{
    FIXME("(%p %s %s %p) never signaled\n", handle, debugstr_w(name), debugstr_guid(app), event);

    if (!name || !app || !event) return E_INVALIDARG;
    return S_OK;
}

HRESULT WINAPI SLUnregisterEvent(HSLC handle, PCWSTR name, const SLID *app, HANDLE event)
{
    TRACE("(%p %s %s %p)\n", handle, debugstr_w(name), debugstr_guid(app), event);
    return S_OK;
}

/* an installation id is derived from the installed product key, and there are none */
HRESULT WINAPI SLGenerateOfflineInstallationId(HSLC handle, const SLID *product, PWSTR *id)
{
    TRACE("(%p %s %p)\n", handle, debugstr_guid(product), id);

    if (!product || !id) return E_INVALIDARG;
    *id = NULL;
    return SL_E_PKEY_NOT_INSTALLED;
}

HRESULT WINAPI SLGenerateOfflineInstallationIdEx(HSLC handle, const SLID *product, const void *info, PWSTR *id)
{
    return SLGenerateOfflineInstallationId(handle, product, id);
}

HRESULT WINAPI SLGetPKeyId(HSLC handle, PCWSTR algorithm, PCWSTR key, UINT size, const BYTE *data, SLID *pkey_id)
{
    FIXME("(%p %s %p %u %p %p) product keys are not supported\n", handle, debugstr_w(algorithm), key, size, data, pkey_id);

    if (!algorithm || !key || !pkey_id) return E_INVALIDARG;
    return SL_E_INVALID_PKEY;
}

HRESULT WINAPI SLGetPolicyInformationDWORD(HSLC handle, PCWSTR value_name, DWORD *value)
{
    TRACE("(%p %s %p)\n", handle, debugstr_w(value_name), value);

    if (!value_name || !value) return E_INVALIDARG;
    return SL_E_VALUE_NOT_FOUND;
}

HRESULT WINAPI SLGetGenuineInformation(const SLID *app, PCWSTR value_name, SLDATATYPE *type, UINT *size, BYTE **data)
{
    FIXME("(%s %s %p %p %p) no genuine state\n", debugstr_guid(app), debugstr_w(value_name), type, size, data);

    if (!app || !value_name || !size || !data) return E_INVALIDARG;
    return clear_value(type, size, data, SL_E_VALUE_NOT_FOUND);
}

HRESULT WINAPI SLInstallProofOfPurchase(HSLC handle, PCWSTR algorithm, PCWSTR key, UINT size, PBYTE data, SLID *pkey_id)
{
    FIXME("(%p %s %p %u %p %p) product keys are not supported\n", handle, debugstr_w(algorithm), key, size, data, pkey_id);

    if (!algorithm || !key || !pkey_id) return E_INVALIDARG;
    return SL_E_INVALID_PKEY;
}
