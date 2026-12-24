#include "AEConfig.h"
#include "AE_EffectVers.h"
#include <AE_General.r>

resource 'PiPL' (16000) {
	{
		Kind { AEEffect },
		Name { "Sanjith Motion Blur" },
		Category { "Sanjith" },
		CodeMacIntel64 {"EffectMain"},
		CodeMacARM64 {"EffectMain"},
		AE_PiPL_Version { 2, 0 },
		AE_Effect_Spec_Version { PF_PLUG_IN_VERSION, PF_PLUG_IN_SUBVERS },
		AE_Effect_Version { 32769 },	/* must match PF_VERSION(0,1,0,DEVELOP,1) in MotionBlur.cpp */
		AE_Effect_Info_Flags { 0 },
		AE_Effect_Global_OutFlags { 0x02000006 },	/* DEEP_COLOR_AWARE | NON_PARAM_VARY | WIDE_TIME_INPUT */
		AE_Effect_Global_OutFlags_2 { 0x00000000 },
		AE_Effect_Match_Name { "SNJT MotionBlur" },
		AE_Reserved_Info { 0 },
		AE_Effect_Support_URL { "" }
	}
};
