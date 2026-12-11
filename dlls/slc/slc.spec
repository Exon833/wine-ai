@ stub SLpAuthenticateGenuineTicketResponse
@ stub SLpBeginGenuineTicketTransaction
@ stub SLpCheckProductKey
@ stub SLpGetGenuineBlob
@ stub SLpGetGenuineLocal
@ stub SLpGetLicenseAcquisitionInfo
@ stub SLpGetMachineUGUID
@ stub SLpVLActivateProduct
@ stdcall SLClose(ptr) sppc.SLClose
@ stdcall SLConsumeRight(ptr ptr ptr wstr ptr) sppc.SLConsumeRight
@ stub SLConsumeWindowsRight
@ stub SLDepositOfflineConfirmationId
@ stub SLFireEvent
@ stdcall SLGenerateOfflineInstallationId(ptr ptr ptr) sppc.SLGenerateOfflineInstallationId
@ stdcall SLGetApplicationInformation(ptr ptr wstr ptr ptr ptr) sppc.SLGetApplicationInformation
@ stdcall SLGetApplicationPolicy(ptr wstr ptr ptr ptr) sppc.SLGetApplicationPolicy
@ stdcall SLGetGenuineInformation(ptr wstr ptr ptr ptr) sppc.SLGetGenuineInformation
@ stdcall SLGetInstalledProductKeyIds(ptr ptr ptr ptr) sppc.SLGetInstalledProductKeyIds
@ stub SLGetInstalledSAMLicenseApplications
@ stdcall SLGetLicense(ptr ptr ptr ptr) sppc.SLGetLicense
@ stdcall SLGetLicenseFileId(ptr long ptr ptr) sppc.SLGetLicenseFileId
@ stdcall SLGetLicenseInformation(ptr ptr wstr ptr ptr ptr) sppc.SLGetLicenseInformation
@ stdcall SLGetLicensingStatusInformation(ptr ptr ptr wstr ptr ptr) sppc.SLGetLicensingStatusInformation
@ stdcall SLGetPKeyId(ptr wstr wstr long ptr ptr) sppc.SLGetPKeyId
@ stdcall SLGetPKeyInformation(ptr ptr wstr ptr ptr ptr) sppc.SLGetPKeyInformation
@ stdcall SLGetPolicyInformation(ptr wstr ptr ptr ptr) sppc.SLGetPolicyInformation
@ stdcall SLGetPolicyInformationDWORD(ptr wstr ptr) sppc.SLGetPolicyInformationDWORD
@ stdcall SLGetProductSkuInformation(ptr ptr wstr ptr ptr ptr) sppc.SLGetProductSkuInformation
@ stub SLGetSAMLicense
@ stdcall SLGetSLIDList(ptr long ptr long ptr ptr) sppc.SLGetSLIDList
@ stdcall SLGetServiceInformation(ptr wstr ptr ptr ptr) sppc.SLGetServiceInformation
@ stdcall SLGetWindowsInformation(wstr ptr ptr ptr)
@ stdcall SLGetWindowsInformationDWORD(wstr ptr)
@ stdcall SLInstallLicense(ptr long ptr ptr) sppc.SLInstallLicense
@ stdcall SLLoadApplicationPolicies(ptr ptr long ptr) sppc.SLLoadApplicationPolicies
@ stdcall SLInstallProofOfPurchase(ptr wstr wstr long ptr ptr) sppc.SLInstallProofOfPurchase
@ stub SLInstallSAMLicense
@ stdcall SLOpen(ptr) sppc.SLOpen
@ stub SLReArmWindows
@ stdcall SLRegisterEvent(ptr wstr ptr long) sppc.SLRegisterEvent
@ stub SLRegisterWindowsEvent
@ stdcall SLUninstallLicense(ptr ptr) sppc.SLUninstallLicense
@ stdcall SLUnloadApplicationPolicies(ptr long) sppc.SLUnloadApplicationPolicies
@ stub SLUninstallProofOfPurchase
@ stub SLUninstallSAMLicense
@ stdcall SLUnregisterEvent(ptr wstr ptr long) sppc.SLUnregisterEvent
@ stub SLUnregisterWindowsEvent
