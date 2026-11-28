@testset "LV2 host and live exports" begin
    mktempdir() do dir
        root = dirname(@__DIR__)
        lilv = AudioPlugins.LV2Host_jll.Lilv_jll
        cc, arch = AudioPlugins._c_compiler(), AudioPlugins._c_arch_flags()
        platform = if Sys.iswindows()
            ["-lavrt", "-lole32", "-luuid", "-luser32", "-lwinmm"]
        elseif Sys.isapple()
            ["-framework", "CoreFoundation", "-framework", "CoreAudio", "-framework", "AudioToolbox"]
        else
            ["-ldl"]
        end
        library = joinpath(dir, "liblv2_host." * Libdl.dlext)
        run(`$cc $arch -std=gnu11 -O2 -fPIC -shared -DAP_LIVE_WITH_DEVICE -I$root/csrc/vendor
             -I$(joinpath(lilv.artifact_dir, "include", "lilv-0"))
             $root/csrc/lv2_host.c $root/csrc/lv2_live.c $root/csrc/clap_live.c $root/csrc/live_device.c
             $(lilv.liblilv_path) -pthread -lm $platform -o $library`)
        host = Libdl.dlopen(library)
        try
            names = (:lv2_host_is_open, :lv2_host_scan, :lv2_host_open, :lv2_host_close, :lv2_in_fill, :lv2_process, :lv2_out_sample, :ap_live_abi_version)
            symbols = map(name -> Libdl.dlsym_e(host, name), names)
            @test all(!=(C_NULL), symbols)
            if all(!=(C_NULL), symbols)
                @test ccall(symbols[1], Cdouble, ()) == 0
                @test ccall(symbols[end], UInt32, ()) == 1
            end
        finally
            Libdl.dlclose(host)
        end
    end
end
