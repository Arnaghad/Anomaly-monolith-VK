#include "stdafx.h"
#include "IRender.h"

IRender_interface::~IRender_interface()
{
};

bool resolve_render_model_path(string_path& path, LPCSTR model_name)
{
	if (!xr_FS || !model_name || !model_name[0])
	{
		path[0] = 0;
		return false;
	}

	if (FS.exist(model_name))
	{
		xr_strcpy(path, model_name);
		return true;
	}

	string_path name;
	if (strext(model_name))
		xr_strcpy(name, model_name);
	else
		strconcat(sizeof(name), name, model_name, ".ogf");

	if ((FS.path_exist("$level$") && FS.exist(path, "$level$", name))
	    || (FS.path_exist("$game_meshes$") && FS.exist(path, "$game_meshes$", name)))
		return true;

	path[0] = 0;
	return false;
}

// resources
IRender_Light::~IRender_Light()
{
	::Render->light_destroy(this);
}

IRender_Glow::~IRender_Glow()
{
	::Render->glow_destroy(this);
}
