/*
 * Software Protection Platform client tests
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

#include <stdarg.h>

#include "windef.h"
#include "winbase.h"
#include "winerror.h"

#include "slpublic.h"
#include "slerror.h"

#include "wine/test.h"

static const SLID test_app = {0x7e5ac0d4, 0x51e2, 0x4b8e, {0x9a, 0x3f, 0x2c, 0x61, 0x0b, 0x7d, 0x44, 0x15}};
static const SLID test_sku = {0x1c9f2b61, 0x8d4a, 0x4e07, {0xb5, 0x2e, 0x63, 0x0a, 0xf1, 0x9c, 0x28, 0x7d}};
static const SLID test_licence = {0x5b0e7a93, 0x2f6c, 0x4d18, {0x8e, 0x41, 0x9d, 0x37, 0xc2, 0x05, 0x6a, 0xe8}};

/* an unsigned XrML licence in the shape of an installer's ul-oob licence */
static const char test_licence_text[] =
    "\xef\xbb\xbf<?xml version=\"1.0\" encoding=\"utf-8\"?>"
    "<rg:licenseGroup xmlns:rg=\"urn:mpeg:mpeg21:2003:01-REL-R-NS\">"
    "<r:license xmlns:r=\"urn:mpeg:mpeg21:2003:01-REL-R-NS\" licenseId=\"{5b0e7a93-2f6c-4d18-8e41-9d37c2056ae8}\">"
    "<r:title>Wine test licence</r:title>"
    "<r:otherInfo><tm:infoTables xmlns:tm=\"http://www.microsoft.com/DRM/XrML2/TM/v2\"><tm:infoList tag=\"#global\">"
    "<tm:infoStr name=\"licenseType\">msft:sl/EUL/GENERIC/PUBLIC</tm:infoStr>"
    "<tm:infoStr name=\"productSkuId\">{1C9F2B61-8D4A-4E07-B52E-630AF19C287D}</tm:infoStr>"
    "<tm:infoStr name=\"applicationId\">{7e5ac0d4-51e2-4b8e-9a3f-2c610b7d4415}</tm:infoStr>"
    "<tm:infoStr name=\"productName\">Wine test product</tm:infoStr>"
    "</tm:infoList></tm:infoTables></r:otherInfo></r:license></rg:licenseGroup>";

static HRESULT (WINAPI *pSLSetAuthenticationData)(HSLC, UINT, const BYTE *);
static HRESULT (WINAPI *pSLGetAuthenticationResult)(HSLC, UINT *, PBYTE *);
static HRESULT (WINAPI *pSLGetActiveLicenseInfo)(HSLC, const SLID *, UINT *, PBYTE *);

static void test_licence_store(void)
{
    SL_LICENSING_STATUS *status;
    SLID file_id, id, pkey_id, *ids;
    SLDATATYPE type;
    UINT count, size;
    DWORD value;
    BYTE *data;
    HSLC handle;
    HSLP policies;
    HRESULT hr;

    hr = SLOpen(&handle);
    ok(hr == S_OK, "SLOpen failed, hr %#lx\n", hr);

    hr = SLGetLicenseFileId(handle, sizeof(test_licence_text) - 1, (const BYTE *)test_licence_text, &id);
    ok(hr == SL_E_LICENSE_FILE_NOT_INSTALLED, "got hr %#lx\n", hr);
    hr = SLInstallLicense(handle, 6, (const BYTE *)"<foo/>", &file_id);
    ok(hr == SL_E_INVALID_LICENSE, "got hr %#lx\n", hr);
    hr = SLConsumeRight(handle, &test_app, NULL, NULL, NULL);
    ok(hr == SL_E_PRODUCT_SKU_NOT_INSTALLED, "got hr %#lx\n", hr);
    hr = SLGetLicensingStatusInformation(handle, NULL, NULL, NULL, &count, &status);
    ok(hr == SL_E_RIGHT_NOT_CONSUMED, "got hr %#lx\n", hr);

    hr = SLGetServiceInformation(handle, L"ActivePlugins", &type, &size, &data);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(type == SL_DATA_MULTI_SZ && size >= 2 * sizeof(WCHAR) && !((WCHAR *)data)[size / sizeof(WCHAR) - 1]
       && !((WCHAR *)data)[size / sizeof(WCHAR) - 2], "got type %u, size %u\n", type, size);
    LocalFree(data);

    /* an invalid product key is never accepted; Windows may refuse non-administrators first */
    hr = SLInstallProofOfPurchase(handle, L"wine-test", L"wine-test-invalid-key", 0, NULL, &pkey_id);
    ok(hr == SL_E_INVALID_PKEY || broken(FAILED(hr)), "got hr %#lx\n", hr);

    hr = SLInstallLicense(handle, sizeof(test_licence_text) - 1, (const BYTE *)test_licence_text, &file_id);
    /* Windows only accepts signed licences, from administrators */
    ok(hr == S_OK || broken(hr == SL_E_INVALID_LICENSE || hr == E_ACCESSDENIED || hr == SL_E_LUA_ACCESSDENIED),
       "SLInstallLicense failed, hr %#lx\n", hr);
    if (hr != S_OK)
    {
        SLClose(handle);
        return;
    }

    hr = SLGetLicenseFileId(handle, sizeof(test_licence_text) - 1, (const BYTE *)test_licence_text, &id);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(IsEqualGUID(&id, &file_id), "got file id %s\n", wine_dbgstr_guid(&id));

    hr = SLGetSLIDList(handle, SL_ID_APPLICATION, &test_app, SL_ID_PRODUCT_SKU, &count, &ids);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(count == 1 && IsEqualGUID(ids, &test_sku), "got %u ids, %s\n", count, wine_dbgstr_guid(ids));
    LocalFree(ids);
    hr = SLGetSLIDList(handle, SL_ID_PRODUCT_SKU, &test_sku, SL_ID_LICENSE_FILE, &count, &ids);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(count == 1 && IsEqualGUID(ids, &file_id), "got %u ids, %s\n", count, wine_dbgstr_guid(ids));
    LocalFree(ids);
    hr = SLGetSLIDList(handle, SL_ID_LICENSE_FILE, &file_id, SL_ID_LICENSE, &count, &ids);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(count == 1 && IsEqualGUID(ids, &test_licence), "got %u ids, %s\n", count, wine_dbgstr_guid(ids));
    LocalFree(ids);

    hr = SLGetProductSkuInformation(handle, &test_sku, L"Name", &type, &size, &data);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(type == SL_DATA_SZ && size == sizeof(L"Wine test product") && !wcscmp((WCHAR *)data, L"Wine test product"),
       "got type %u, size %u, %s\n", type, size, wine_dbgstr_w((WCHAR *)data));
    LocalFree(data);
    hr = SLGetProductSkuInformation(handle, &test_sku, L"Nonexistent", &type, &size, &data);
    ok(hr == SL_E_VALUE_NOT_FOUND, "got hr %#lx\n", hr);
    hr = SLGetLicenseInformation(handle, &test_licence, L"LicenseType", &type, &size, &data);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(type == SL_DATA_SZ && !wcscmp((WCHAR *)data, L"msft:sl/EUL/GENERIC/PUBLIC"), "got %s\n", wine_dbgstr_w((WCHAR *)data));
    LocalFree(data);

    hr = SLGetLicense(handle, &file_id, &size, &data);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(size == sizeof(test_licence_text) - 1 && !memcmp(data, test_licence_text, size), "got size %u\n", size);
    LocalFree(data);

    hr = SLGetLicensingStatusInformation(handle, &test_app, &test_sku, NULL, &count, &status);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(count == 1 && IsEqualGUID(&status->SkuId, &test_sku) && status->eStatus == SL_LICENSING_STATUS_UNLICENSED,
       "got %u statuses, status %u\n", count, count ? status->eStatus : 0);
    ok(count && !status->dwGraceTime && !status->dwTotalGraceDays && !status->qwValidityExpiration,
       "got grace time or expiry\n");
    LocalFree(status);
    hr = SLConsumeRight(handle, &test_app, NULL, NULL, NULL);
    ok(hr == SL_E_RIGHT_NOT_GRANTED, "got hr %#lx\n", hr);
    /* the previous consumption result lists the SKUs that were evaluated */
    hr = SLGetLicensingStatusInformation(handle, NULL, NULL, NULL, &count, &status);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    ok(count == 1 && IsEqualGUID(&status->SkuId, &test_sku) && status->eStatus == SL_LICENSING_STATUS_UNLICENSED,
       "got %u statuses, status %u\n", count, count ? status->eStatus : 0);
    ok(count && !status->dwGraceTime && !status->dwTotalGraceDays && !status->qwValidityExpiration,
       "got grace time or expiry\n");
    LocalFree(status);

    hr = SLGetInstalledProductKeyIds(handle, &test_sku, &count, &ids);
    ok(hr == S_OK && !count && !ids, "got hr %#lx, %u ids\n", hr, count);
    hr = SLLoadApplicationPolicies(&test_app, &test_sku, 0, &policies);
    ok(hr == S_OK && policies, "got hr %#lx\n", hr);
    hr = SLGetApplicationPolicy(policies, L"Kernel-ExpirationDate", &type, &size, &data);
    ok(hr == SL_E_VALUE_NOT_FOUND, "got hr %#lx\n", hr);
    hr = SLUnloadApplicationPolicies(policies, 0);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    pSLSetAuthenticationData = (void *)GetProcAddress(LoadLibraryA("sppc.dll"), "SLSetAuthenticationData");
    pSLGetAuthenticationResult = (void *)GetProcAddress(LoadLibraryA("sppc.dll"), "SLGetAuthenticationResult");
    hr = pSLSetAuthenticationData(handle, 4, (const BYTE *)"data");
    ok(hr == S_OK, "got hr %#lx\n", hr);
    hr = pSLGetAuthenticationResult(handle, &size, &data);
    ok(hr == SL_E_VALUE_NOT_FOUND, "got hr %#lx\n", hr);

    /* an installed licence without a granted right yields no policy, active licence or genuine state */
    hr = SLGetPolicyInformationDWORD(handle, L"Kernel-ExpirationDate", &value);
    ok(hr == SL_E_VALUE_NOT_FOUND, "got hr %#lx\n", hr);
    pSLGetActiveLicenseInfo = (void *)GetProcAddress(LoadLibraryA("sppc.dll"), "SLGetActiveLicenseInfo");
    hr = pSLGetActiveLicenseInfo(handle, &test_app, &size, &data);
    ok(hr == SL_E_VALUE_NOT_FOUND && !size && !data, "got hr %#lx, size %u\n", hr, size);
    hr = SLGetGenuineInformation(&test_app, L"SL_BRT_DATA", &type, &size, &data);
    ok(hr == SL_E_VALUE_NOT_FOUND && type == SL_DATA_NONE && !size && !data, "got hr %#lx, type %u, size %u\n",
       hr, type, size);

    hr = SLUninstallLicense(handle, &file_id);
    ok(hr == S_OK, "got hr %#lx\n", hr);
    hr = SLUninstallLicense(handle, &file_id);
    ok(hr == SL_E_LICENSE_FILE_NOT_INSTALLED, "got hr %#lx\n", hr);
    hr = SLGetSLIDList(handle, SL_ID_APPLICATION, &test_app, SL_ID_PRODUCT_SKU, &count, &ids);
    ok(hr == SL_E_VALUE_NOT_FOUND, "got hr %#lx\n", hr);
    hr = SLConsumeRight(handle, &test_app, NULL, NULL, NULL);
    ok(hr == SL_E_PRODUCT_SKU_NOT_INSTALLED, "got hr %#lx\n", hr);

    hr = SLClose(handle);
    ok(hr == S_OK, "SLClose failed, hr %#lx\n", hr);
}

START_TEST(sppc)
{
    test_licence_store();
}
