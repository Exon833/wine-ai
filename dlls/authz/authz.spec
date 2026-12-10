@ stdcall AuthzAccessCheck(long ptr ptr ptr ptr ptr long ptr ptr)
@ stdcall AuthzAddSidsToContext(ptr ptr long ptr long ptr)
@ stub AuthzCachedAccessCheck
@ stub AuthzEnumerateSecurityEventSources
@ stub AuthzEvaluateSacl
@ stub AuthzFreeAuditEvent
@ stdcall AuthzFreeContext(ptr)
@ stdcall AuthzFreeHandle(ptr)
@ stdcall AuthzFreeResourceManager(ptr)
@ stdcall AuthzGetInformationFromContext(ptr long long ptr ptr)
@ stdcall AuthzInitializeContextFromAuthzContext(long ptr ptr int64 ptr ptr)
@ stdcall AuthzInitializeContextFromSid(long ptr ptr ptr int64 ptr ptr)
@ stdcall AuthzInitializeContextFromToken(long ptr ptr ptr int64 ptr ptr)
@ stub AuthzInitializeObjectAccessAuditEvent
@ stub AuthzInitializeObjectAccessAuditEvent2
@ stdcall AuthzInitializeResourceManager(long ptr ptr ptr wstr ptr)
@ stdcall AuthzInstallSecurityEventSource(long ptr)
@ stub AuthzOpenObjectAudit
@ stub AuthzRegisterSecurityEventSource
@ stub AuthzReportSecurityEvent
@ stub AuthzReportSecurityEventFromParams
@ stub AuthzUninstallSecurityEventSource
@ stub AuthzUnregisterSecurityEventSource
@ stub AuthziAllocateAuditParams
@ stub AuthziCheckContextMembership
@ stub AuthziFreeAuditEventType
@ stub AuthziFreeAuditParams
@ stub AuthziFreeAuditQueue
@ stub AuthziGenerateAdminAlertAuditW
@ stub AuthziInitializeAuditEvent
@ stub AuthziInitializeAuditEventType
@ stub AuthziInitializeAuditParams
@ stub AuthziInitializeAuditParamsFromArray
@ stub AuthziInitializeAuditParamsWithRM
@ stub AuthziInitializeAuditQueue
@ stub AuthziInitializeContextFromSid
@ stub AuthziLogAuditEvent
@ stub AuthziModifyAuditEvent2
@ stub AuthziModifyAuditEvent
@ stub AuthziModifyAuditEventType
@ stub AuthziModifyAuditQueue
@ stub AuthziSourceAudit
