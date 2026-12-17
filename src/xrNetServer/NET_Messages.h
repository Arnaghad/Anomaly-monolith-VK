#pragma once
#pragma pack(push,1)

#ifndef _WIN32
inline constexpr u32 DPNSEND_NOCOMPLETE = 0x0002;
inline constexpr u32 DPNSEND_GUARANTEED = 0x0008;
inline constexpr u32 DPNSEND_NONSEQUENTIAL = 0x0010;
inline constexpr u32 DPNSEND_PRIORITY_HIGH = 0x0080;
#endif

#define	DPNSEND_IMMEDIATELLY				0x0100

IC u32 net_flags(BOOL bReliable = FALSE, BOOL bSequental = TRUE, BOOL bHighPriority = FALSE,
                 BOOL bSendImmediatelly = FALSE)
{
	return
		(bReliable ? DPNSEND_GUARANTEED : DPNSEND_NOCOMPLETE) |
		(bSequental ? 0 : DPNSEND_NONSEQUENTIAL) |
		(bHighPriority ? DPNSEND_PRIORITY_HIGH : 0) |
		(bSendImmediatelly ? DPNSEND_IMMEDIATELLY : 0);
}

struct MSYS_CONFIG
{
	u32 sign1; // 0x12071980;
	u32 sign2; // 0x26111975;
};

struct MSYS_PING
{
	u32 sign1; // 0x12071980;
	u32 sign2; // 0x26111975;
	u32 dwTime_ClientSend;
	u32 dwTime_Server;
	u32 dwTime_ClientReceive;
};


#pragma pack(pop)
