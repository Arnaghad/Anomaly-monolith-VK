#pragma once

// A denser atlas only changes sampling. Layout and advances stay in CGameFont.
struct FontAtlas
{
	xr_vector<Fvector> glyphs;
	float height = 0.f;

	ENGINE_API LPCSTR select(LPCSTR texture, string_path& resolved);
};
