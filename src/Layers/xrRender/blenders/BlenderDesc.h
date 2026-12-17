#pragma once

#pragma pack(push,4)
class ECORE_API CBlender_DESC
{
public:
	CLASS_ID CLS;
	string128 cName;
	string32 cComputer;
	u32 cTime;
	u16 version;

	CBlender_DESC()
	{
		CLS = CLASS_ID(0);
		cName[0] = 0;
		cComputer[0] = 0;
		cTime = 0;
		version = 0;
	}

	void Setup(LPCSTR N);
};

#pragma pack(pop)
