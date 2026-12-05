using Libdl, TOML

const GRAPH_BUILD = build_lv2_graph_isolation!(mktempdir())
const GRAPH_LIBRARY = GRAPH_BUILD.library

@testset "Named LV2 graph symbols" begin
    path = lv2_default_path(lv2_test_bundle())
    @test GRAPH_LIBRARY != lv2_lib_path()
    normal = Lv2Instance(path; uri = GAIN, block_size = 4)
    graph = ccall(
        (:lv2_host_open_isolated_instance, GRAPH_LIBRARY), Cdouble,
        (Cstring, Cstring, Cstring, Cdouble, Cdouble, Cdouble, Cint),
        GRAPH_BUILD.worker, path, GAIN, 48000, 4, 1, 2000
    )
    try
        @test isfinite(graph)
        input = ccall(
            (:lv2_in_tone_for, GRAPH_LIBRARY), Cdouble,
            (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble), graph, 4 / 48000, LV2_WAVE_IMPULSE, 0, 1
        )
        output = ccall(
            (:lv2_process_for, GRAPH_LIBRARY), Cdouble,
            (Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble, Cdouble),
            graph, input, 0, 0.5, -1, 0, -1, 0, -1, 0
        )
        samples = [
            ccall(
                (:lv2_out_sample_for, GRAPH_LIBRARY), Cdouble,
                (Cdouble, Cdouble, Cdouble, Cdouble), graph, output, frame, 0
            ) for frame in 0:3
        ]
        @test samples == [0.5, 0.0, 0.0, 0.0]
        token = lv2_fill!(normal, INPUT)
        result = AudioPlugins.lv2_process(normal, token, 0, 0.25, -1, 0, -1, 0, -1, 0)
        @test lv2_out(normal, result) == INPUT .* 0.25
    finally
        ccall((:lv2_host_close_instance, GRAPH_LIBRARY), Cvoid, (Cdouble,), graph)
        lv2_close!(normal)
    end
end

function test_standalone_lv2_graph(directory, library, worker)
    cc = AudioPlugins._c_compiler()
    probe = joinpath(directory, "graph")
    probe_source = joinpath(@__DIR__, "probe_lv2_graph_isolation.c")
    fault_path = build_fault_bundle(directory)
    path = lv2_default_path(lv2_test_bundle())
    midi_path = lv2_default_path(lv2_midi_test_bundle(; force = true))
    teardown = joinpath(directory, "atom-teardown")
    link = `$cc -std=gnu11 -O2 -Wall -Wextra -Werror -o $probe $probe_source $library -lm`
    run(addenv(link, "LD_LIBRARY_PATH" => nothing))
    command = addenv(`$probe $worker $path $fault_path $midi_path $teardown`, "LD_LIBRARY_PATH" => nothing)
    return @test success(run(ignorestatus(command)))
end

@testset "Standalone LV2 graph" begin
    mktempdir() do directory
        test_standalone_lv2_graph(directory, GRAPH_LIBRARY, GRAPH_BUILD.worker)
    end
end

function shadow_serd_environment(directory, override_dir)
    cc = AudioPlugins._c_compiler()
    shadow = joinpath(directory, "libshadow-serd.so")
    run(pipeline(IOBuffer("void shadow_serd(void) {}"), `$cc -shared -fPIC -Wl,-soname,libshadow-serd.so -o $shadow -x c -`))
    bin = mkdir(joinpath(directory, "bin"))
    wrapper = joinpath(bin, "cc")
    write(
        wrapper, raw"""
        #!/bin/sh
        for flag do
            if [ "$flag" = -DLV2_GRAPH_ISOLATION ]; then
                ln -s "$AP_TEST_SHADOW_SERD" "$AP_TEST_SERD_LINK" || exit 1
                trap 'rm -f "$AP_TEST_SERD_LINK"' EXIT
                "$AP_TEST_GRAPH_CC" "$@"
                exit $?
            fi
        done
        exec "$AP_TEST_GRAPH_CC" "$@"
        """
    )
    chmod(wrapper, 0o700)
    return (
        "PATH" => join((bin, ENV["PATH"]), ':'),
        "AP_TEST_GRAPH_CC" => cc,
        "AP_TEST_SHADOW_SERD" => shadow,
        "AP_TEST_SERD_LINK" => joinpath(override_dir, "libserd-0.so.0"),
    )
end

@testset "Standalone LV2 graph with a $package override" for (package, uuid, key) in (
        ("LV2Host_jll", string(Base.PkgId(AudioPlugins.LV2Host_jll).uuid), "liblv2_host_path"),
        ("Serd_jll", "0d4e85e1-a563-5338-9f64-3e4dc8b67009", "libserd_path"),
    )
    mktempdir() do directory
        override_dir = mkdir(joinpath(directory, "override"))
        host_override = package == "LV2Host_jll"
        registered = host_override ? lv2_lib_path() : Libdl.dlpath("libserd-0.so.0")
        filename = host_override ? "liblv2_host.so" : "libserd-0.so.0"
        override = cp(registered, joinpath(override_dir, filename); follow_symlinks = true)
        open(joinpath(directory, "Project.toml"), "w") do io
            TOML.print(
                io, Dict(
                    "extras" => Dict(package => uuid),
                    "preferences" => Dict(package => Dict(key => override)),
                )
            )
        end
        build = """
        using AudioPlugins, Libdl
        library = ARGS[3] == "LV2Host_jll" ? lv2_lib_path() : Libdl.dlpath("libserd-0.so.0")
        @assert library == ARGS[1]
        graph = build_lv2_graph_isolation!(ARGS[2])
        println(graph.library)
        println(graph.worker)
        """
        project = dirname(Base.active_project())
        command = `$(Base.julia_cmd()) --startup-file=no --project=$project -e $build $override $directory $package`
        load_path = join((directory, "@", "@stdlib"), ':')
        command = addenv(command, "JULIA_LOAD_PATH" => load_path)
        if host_override
            command = addenv(command, shadow_serd_environment(directory, override_dir)...)
        end
        library, worker = readlines(command)
        test_standalone_lv2_graph(directory, library, worker)
    end
end

@testset "Graph libraries export host symbols" begin
    mktempdir() do directory
        clap_build = build_clap_graph_isolation!(directory)
        clap = Libdl.dlopen(clap_build.library, Libdl.RTLD_NOW | Libdl.RTLD_GLOBAL)
        lv2 = Libdl.dlopen(GRAPH_LIBRARY, Libdl.RTLD_NOW | Libdl.RTLD_GLOBAL)
        try
            transport_api = (
                :clap_isolation_start, :clap_isolation_scan, :clap_isolation_open,
                :clap_isolation_process, :clap_isolation_close, :clap_isolation_dispose,
            )
            private_symbols = (
                :start_worker, :exchange, :monotonic_ms, :isolation_command, :isolation_graph_error,
            )
            for library in (clap, lv2), symbol in (transport_api..., private_symbols...)
                @test Libdl.dlsym_e(library, symbol) == C_NULL
            end
            for (library, host_api) in (
                        (clap, (:clap_host_open_isolated_instance, :clap_process_for, :clap_host_close_instance)),
                        (lv2, (:lv2_host_open_isolated_instance, :lv2_process_for, :lv2_host_close_instance)),
                    ), symbol in host_api
                @test Libdl.dlsym_e(library, symbol) != C_NULL
            end
            client = AudioPlugins._LV2_ISOLATION_BUILD[].library
            for symbol in transport_api
                @test Libdl.dlsym_e(client, symbol) != C_NULL
            end
            for symbol in private_symbols
                @test Libdl.dlsym_e(client, symbol) == C_NULL
            end
        finally
            Libdl.dlclose(lv2)
            Libdl.dlclose(clap)
        end
    end
end
