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

@testset "Standalone LV2 graph" begin
    mktempdir() do directory
        cc = AudioPlugins._c_compiler()
        probe = joinpath(directory, "graph")
        probe_source = joinpath(@__DIR__, "probe_lv2_graph_isolation.c")
        fault_path = build_fault_bundle(directory)
        path = lv2_default_path(lv2_test_bundle())
        midi_path = lv2_default_path(lv2_midi_test_bundle(; force = true))
        teardown = joinpath(directory, "atom-teardown")
        link = `$cc -std=gnu11 -O2 -Wall -Wextra -Werror -o $probe $probe_source $GRAPH_LIBRARY -lm`
        run(addenv(link, "LD_LIBRARY_PATH" => nothing))
        command = addenv(`$probe $(GRAPH_BUILD.worker) $path $fault_path $midi_path $teardown`, "LD_LIBRARY_PATH" => nothing)
        @test success(run(ignorestatus(command)))
    end
end

@testset "Standalone LV2 graph with a host override" begin
    mktempdir() do directory
        cc = AudioPlugins._c_compiler()
        override = cp(lv2_lib_path(), joinpath(directory, "liblv2_host.so"); follow_symlinks = true)
        shadow = joinpath(directory, "libserd-0.so")
        run(pipeline(IOBuffer("void shadow_serd(void) {}"), `$cc -shared -fPIC -Wl,-soname,libshadow-serd.so -o $shadow -x c -`))
        uuid = string(Base.PkgId(AudioPlugins.LV2Host_jll).uuid)
        open(joinpath(directory, "Project.toml"), "w") do io
            TOML.print(
                io, Dict(
                    "extras" => Dict("LV2Host_jll" => uuid),
                    "preferences" => Dict("LV2Host_jll" => Dict("liblv2_host_path" => override)),
                )
            )
        end
        build = """
        using AudioPlugins
        @assert lv2_lib_path() == ARGS[1]
        println(build_lv2_graph_isolation!(ARGS[2]).library)
        """
        project = dirname(Base.active_project())
        command = `$(Base.julia_cmd()) --startup-file=no --project=$project -e $build $override $directory`
        load_path = join((directory, "@", "@stdlib"), ':')
        graph = chomp(read(addenv(command, "JULIA_LOAD_PATH" => load_path), String))
        source = joinpath(@__DIR__, "probe_lv2_graph_isolation.c")
        probe = joinpath(directory, "graph")
        link = `$cc -std=gnu11 -O2 -Wall -Wextra -Werror -o $probe $source $graph -lm`
        @test success(run(ignorestatus(addenv(link, "LD_LIBRARY_PATH" => nothing))))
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
