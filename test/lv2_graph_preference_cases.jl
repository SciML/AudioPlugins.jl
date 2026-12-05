using AudioPlugins, Libdl, Test, TOML
using Serd_jll: Serd_jll, libserd

include("lv2_isolation_fixtures.jl")

function build_lv2_graph_in_child(setup, directory, args...; env = ())
    script = setup * "\n" * """
        graph = build_lv2_graph_isolation!(ARGS[1])
        println(graph.library)
        println(graph.worker)
        """
    project = dirname(Base.active_project())
    caches = VERSION >= v"1.11" ? "existing" : "no"
    command = `$(Base.julia_cmd()) --startup-file=no --compiled-modules=$caches --project=$project -e $script $directory $args`
    return readlines(addenv(command, env...))
end

@testset "Standalone LV2 graph with JLL overrides" begin
    @testset "$filename override" for (package, filename) in (
            ("LV2Host_jll", "liblv2_host.so"),
            ("Serd_jll", "libserd-0.so.0"),
            ("Serd_jll", "libserd-0.so"),
            ("Serd_jll", "repacked-serd.so"),
        )
        mktempdir() do directory
            override_dir = mkdir(joinpath(directory, "override"))
            host_override = package == "LV2Host_jll"
            registered = host_override ? lv2_lib_path() : libserd
            module_id = Base.PkgId(host_override ? AudioPlugins.LV2Host_jll : Serd_jll)
            key = host_override ? "liblv2_host_path" : "libserd_path"
            override = cp(registered, joinpath(override_dir, filename); follow_symlinks = true)
            loader_path = nothing
            if !host_override && filename != "libserd-0.so.0"
                loader_path = mkdir(joinpath(directory, "loader"))
                symlink(override, joinpath(loader_path, "libserd-0.so.0"))
            end
            open(joinpath(directory, "Project.toml"), "w") do io
                TOML.print(
                    io, Dict(
                        "extras" => Dict(package => string(module_id.uuid)),
                        "preferences" => Dict(package => Dict(key => override)),
                    )
                )
            end
            setup = """
            using AudioPlugins
            using Serd_jll: libserd
            selected = ARGS[3] == "LV2Host_jll" ? lv2_lib_path() : libserd
            @assert selected == ARGS[2]
            """
            load_path = join((directory, "@", "@stdlib"), ':')
            library, worker = build_lv2_graph_in_child(
                setup, directory, override, package;
                env = ("JULIA_LOAD_PATH" => load_path, "LD_LIBRARY_PATH" => loader_path),
            )
            shadow = nothing
            if host_override
                cc = AudioPlugins._c_compiler()
                shadow = joinpath(override_dir, "libserd-0.so.0")
                run(pipeline(IOBuffer("void shadow_serd(void) {}"), `$cc -shared -fPIC -Wl,-soname,libshadow-serd.so -o $shadow -x c -`))
            end
            test_standalone_lv2_graph(directory, library, worker; loader_path, shadow)
        end
    end
end

@testset "Standalone LV2 graph with preloaded Serd" begin
    @testset "$mode preload" for mode in ("relative", "unlinked")
        mktempdir() do directory
            foreign_library = cp(libserd, joinpath(directory, "foreign-serd.so"); follow_symlinks = true)
            setup = """
            using Libdl
            foreign_library, mode, configured = ARGS[2:4]
            flags = RTLD_LAZY | RTLD_LOCAL
            preloaded = if mode == "relative"
                cd(dirname(foreign_library)) do
                    dlopen("./" * basename(foreign_library), flags)
                end
            else
                handle = dlopen(foreign_library, flags)
                rm(foreign_library)
                handle
            end
            using AudioPlugins
            using Serd_jll: libserd
            @assert libserd == configured
            @assert dlpath("libserd-0.so.0") == dlpath(preloaded)
            """
            library, worker = build_lv2_graph_in_child(
                setup, directory, foreign_library, mode, libserd; env = ("LD_LIBRARY_PATH" => nothing,),
            )
            test_standalone_lv2_graph(directory, library, worker)
        end
    end
end
