@testset "LV2 host and live exports" begin
    mktempdir() do dir
        root = dirname(@__DIR__)
        lilv = AudioPlugins.LV2Host_jll.Lilv_jll
        cc, arch = AudioPlugins._c_compiler(), AudioPlugins._c_arch_flags()
        platform = if Sys.iswindows()
            ["-lole32", "-luuid", "-luser32", "-lwinmm"]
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
        if Sys.iswindows() && Sys.which("objdump") !== nothing
            imports = lowercase(read(`objdump -p $library`, String))
            @test !occursin("avrt.dll", imports)
        end
        host = Libdl.dlopen(library)
        try
            names = (
                :lv2_host_is_open, :lv2_host_scan, :lv2_host_open, :lv2_host_close,
                :lv2_in_fill, :lv2_process, :lv2_out_sample,
                :lv2_host_open_instance, :lv2_host_close_instance, :lv2_host_is_open_for,
                :lv2_in_fill_for, :lv2_process_for, :lv2_out_sample_for,
                :lv2_set_param, :lv2_set_param_for, :lv2_expect, :lv2_expect_for,
                :lv2_in_copy_for, :ap_live_abi_version,
            )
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
