set_xmakever('3.0.1')
set_project('ShadowWolf')
set_version(os.getenv('CLIBDT_PROJECT_VERSION') or '1.0.0')
set_languages('c++23')
add_rules('mode.debug', 'mode.release', 'mode.releasedbg')
set_policy('package.requires_lock', true)
local shared = os.getenv('CLIBDT_COMMONLIB_SOURCE')
includes(path.join(shared, 'xmake.lua'))
target('commonlibsse-ng')
    before_config(function(target)
        local header = target:pcheaderfile('cxx')
        if header then target:pcheaderfile_set('cxx', path.absolute(header)) end
    end)
target_end()
target('ShadowWolf')
    add_deps('commonlibsse-ng')
    local runtime = 'se_ae'
    if has_config('skyrim_vr') then runtime = 'vr'
    elseif has_config('skyrim_ae') and not has_config('skyrim_se') then runtime = 'ae'
    elseif has_config('skyrim_se') and not has_config('skyrim_ae') then runtime = 'se' end
    add_rules('commonlibsse-ng.plugin', {name='ShadowWolf', author='Razenka', description=os.getenv('CLIBDT_PROJECT_DESCRIPTION') or '', runtime=runtime})
    add_files('src/**.cpp')
    add_headerfiles('src/**.h')
    add_includedirs('src')
    for _, variable in ipairs({'CLIBDT_CLIBUTIL_SOURCE', 'CLIBDT_XBYAK_SOURCE'}) do
        local root = os.getenv(variable)
        if root and #root > 0 then
            for _, include in ipairs({root, path.join(root, 'include'), path.join(root, 'include/CLIBUtil/detail')}) do
                if os.isdir(include) then add_includedirs(include) end
            end
        end
    end
target_end()
