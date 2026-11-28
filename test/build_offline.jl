using vst3sdk_jll
function build_offline(dir; root = dirname(@__DIR__))
    mkpath(dir)
    lilv = AudioPlugins.LV2Host_jll.Lilv_jll
    sdk = joinpath(vst3sdk_jll.artifact_dir, "include", "vst3sdk")
    sdklib = joinpath(vst3sdk_jll.artifact_dir, "lib", "vst3sdk")
    cc, cxx = AudioPlugins._c_compiler(), AudioPlugins._cxx_compiler()
    arch = AudioPlugins._c_arch_flags()
    lv2 = joinpath(dir, "liblv2_host." * Libdl.dlext)
    run(`$cc $arch -std=gnu99 -O2 -fPIC -shared -Wall -Wextra -I$root/csrc/vendor
         -I$(joinpath(lilv.artifact_dir, "include", "lilv-0"))
         $root/csrc/lv2_host.c $(lilv.liblilv_path) -lm -o $lv2`)
    hosting = joinpath(sdk, "public.sdk", "source", "vst", "hosting")
    platform = if Sys.iswindows()
        ["-lavrt", "-lole32", "-luuid", "-luser32", "-lwinmm", "-lshlwapi", "-lshell32", "-Wl,--export-all-symbols", "-static-libstdc++", "-static-libgcc"]
    elseif Sys.isapple()
        ["-framework", "CoreFoundation", "-framework", "CoreAudio", "-framework", "AudioToolbox", "-framework", "Cocoa"]
    else
        ["-ldl", "-lm"]
    end
    module_file = Sys.iswindows() ? "module_win32.cpp" : Sys.isapple() ? "module_mac.mm" : "module_linux.cpp"
    conversion = joinpath(sdk, "public.sdk", "source", "vst", "utility", "stringconvert.cpp")
    common_conversion = joinpath(sdk, "public.sdk", "source", "common", "commonstringconvert.cpp")
    module_object = joinpath(dir, "offline_module.o")
    module_flags = Sys.isapple() ? ["-fobjc-arc"] : String[]
    run(`$cxx $arch -std=c++17 -O2 -fPIC -DRELEASE=1 -I$sdk $module_flags
         -c $hosting/$module_file -o $module_object`)
    vst3 = joinpath(dir, "libvst3_host." * Libdl.dlext)
    run(`$cxx $arch -std=c++17 -O2 -fPIC -shared -fvisibility=hidden -DRELEASE=1 -I$sdk
         $root/csrc/vst3_host.cpp $hosting/plugprovider.cpp $conversion $common_conversion $module_object
         -L$sdklib -lsdk_hosting -lsdk_common -lsdk -lbase -lpluginterfaces
         -pthread $platform -o $vst3`)
    return lv2, vst3
end
