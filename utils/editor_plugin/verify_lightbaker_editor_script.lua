local script_path = assert(arg[1], "Expected editor script path")
local bob_calls = {}
local execute_calls = {}
local opened_files = {}
local save_calls = 0
local real_io_open = io.open
local single_lightmap_resource = io.stdout
local single_probe_resource = io.stderr
local texture_profiles

io.open = function(path, mode)
    if path == "/absolute/build/default/examples/cornell/cornell_lightmap_diagnostics.json" then
        local closed = false
        return {
            read = function(_, format)
                assert(not closed)
                assert(format == "*a")
                return '{"status":"ok","triangles":12,"overlap_texels":0}\n'
            end,
            close = function()
                closed = true
            end
        }
    end
    if path:match("^/absolute/.+_probe_report%.json$") then
        local closed = false
        return {
            read = function(_, format)
                assert(not closed)
                assert(format == "*a")
                return '{"status":"ok","probe_count":125,"invalid_percentage":2.4,"cache":{"hits":2,"misses":0}}\n'
            end,
            close = function()
                closed = true
            end
        }
    end
    return real_io_open(path, mode)
end

editor = {
    platform = "arm64-macos",
    can_get = function(resource, property)
        if resource == single_lightmap_resource then
            return property == "path"
        end
        if resource == single_probe_resource then
            return property == "path"
        end
        return property == "path" and type(resource.path) == "string"
    end,
    get = function(resource, property)
        if resource == "/game.project" then
            assert(property == "graphics.texture_profiles")
            return texture_profiles
        end
        assert(property == "path")
        if resource == single_lightmap_resource then
            return "/examples/cornell/cornell.lightmap"
        end
        if resource == single_probe_resource then
            return "/examples/cornell/cornell.probevolume"
        end
        return resource.path
    end,
    command = function(command)
        return command
    end,
    bob = function(options, command)
        bob_calls[#bob_calls + 1] = {
            options = options,
            command = command
        }
    end,
    save = function()
        save_calls = save_calls + 1
    end,
    external_file_attributes = function(path)
        if path == "lightbaker/plugins/bin/arm64-macos/lightmap-bake" then
            return {exists = true, is_file = true, path = "/absolute/lightmap-bake"}
        end
        if path:match("^build/default/.+_lightmap_preview%.png$")
            or path == "build/default/examples/cornell/cornell_lightmap_diagnostics.json"
            or path:match("^[^/].+_lightmap_preview%.png$")
            or path:match("^build/default/.+_probe_preview%.png$")
            or path:match("^build/default/.+_probe_diagnostics%.json$")
            or path:match("^[^/].+_probe_preview%.png$")
            or path:match("^[^/].+_probe_report%.json$") then
            return {exists = true, is_file = true, path = "/absolute/" .. path}
        end
        return {exists = false, is_file = false, path = "/absolute/" .. path}
    end,
    execute = function(...)
        local args = {...}
        execute_calls[#execute_calls + 1] = args
        return '{"status":"ok","output":"model_lightmapped.glb"}'
    end,
    open_external_file = function(path)
        opened_files[#opened_files + 1] = path
    end
}

local module = assert(dofile(script_path))
local commands = assert(module.get_commands())
assert(#commands == 5, "Expected lightmap and probe volume editor commands")

local bake = commands[1]
assert(bake.id == "lightbaker.bake-lightmaps")
assert(bake.label == "Bake Lightmaps")
assert(bake.locations[1] == "Assets")
assert(bake.query.selection.type == "resource")
assert(bake.query.selection.cardinality == "many")

assert(not bake.active({selection = {}}))
assert(not bake.active({selection = {{path = "/examples/cornell/cornell.collection"}}}))
assert(not bake.active({selection = {
    {path = "/examples/cornell/cornell.lightmap"},
    {path = "/examples/cornell/cornell.collection"}
}}))
assert(bake.active({selection = {{path = "/examples/cornell/cornell.lightmap"}}}))

bake.run({selection = {
    {path = "/z/last.lightmap"},
    {path = "/a/first.lightmap"}
}})
assert(#bob_calls == 1)
assert(bob_calls[1].command == "build")
local inputs = bob_calls[1].options.build_input
assert(#inputs == 3)
assert(inputs[1] == "a/first.lightmap")
assert(inputs[2] == "z/last.lightmap")
assert(inputs[3] == "builtins/graphics/default.texture_profiles")
assert(save_calls == 1)
assert(#execute_calls == 2)
assert(execute_calls[1][1] == "cp")
assert(execute_calls[1][3] == "a/first_lightmap_preview.png")
assert(execute_calls[2][3] == "z/last_lightmap_preview.png")

execute_calls = {}

local generate_uvs = commands[2]
assert(generate_uvs.id == "lightbaker.generate-lightmap-uvs")
assert(generate_uvs.label == "Generate Lightmap UVs")
assert(not generate_uvs.active({selection = {{path = "/examples/cornell/cornell.model"}}}))
assert(not generate_uvs.active({selection = {{path = "/a/room.gltf"}, {path = "/a/room.glb"}}}))
assert(generate_uvs.active({selection = {{path = "/examples/cornell/cornell.gltf"}}}))
assert(generate_uvs.active({selection = {
    {path = "/z/model.glb"},
    {path = "/a/room.glb"}
}}))
generate_uvs.run({selection = {{path = "/props/model.glb"}, {path = "/rooms/gallery.gltf"}}})
assert(#execute_calls == 2)
assert(execute_calls[2][3] == "rooms/gallery.gltf")
assert(execute_calls[2][4] == "rooms/gallery_lightmapped.glb")
local execute = execute_calls[1]
assert(execute[1] == "/absolute/lightmap-bake")
assert(execute[2] == "--generate-uv")
assert(execute[3] == "props/model.glb")
assert(execute[4] == "props/model_lightmapped.glb")
assert(execute[5] == "--resolution" and execute[6] == "2048")
assert(execute[7] == "--padding" and execute[8] == "4")
assert(execute[9].reload_resources and execute[9].out == "capture")

local preview = commands[3]
assert(preview.id == "lightbaker.show-lightmap-preview")
assert(preview.label == "Bake and Show Lightmap Preview")
assert(preview.query.selection.cardinality == "one")
assert(preview.active({selection = single_lightmap_resource}))
texture_profiles = "/config/custom.texture_profiles"
preview.run({selection = single_lightmap_resource})
assert(#bob_calls == 2)
assert(save_calls == 2)
assert(bob_calls[2].options.build_input[1] == "examples/cornell/cornell.lightmap")
assert(bob_calls[2].options.build_input[2] == "config/custom.texture_profiles")
assert(#opened_files == 1)
assert(opened_files[1] == "/absolute/examples/cornell/cornell_lightmap_preview.png")

execute_calls = {}

local bake_probes = commands[4]
assert(bake_probes.id == "lightbaker.bake-probe-volumes")
assert(bake_probes.label == "Bake Probe Volume")
assert(bake_probes.query.selection.cardinality == "many")
assert(not bake_probes.active({selection = {{path = "/examples/cornell/cornell.lightmap"}}}))
assert(bake_probes.active({selection = {{path = "/examples/cornell/cornell.probevolume"}}}))
bake_probes.run({selection = {
    {path = "/z/last.probevolume"},
    {path = "/a/first.probevolume"}
}})
assert(#bob_calls == 3)
assert(save_calls == 3)
assert(bob_calls[3].options.build_input[1] == "a/first.probevolume")
assert(bob_calls[3].options.build_input[2] == "z/last.probevolume")
assert(bob_calls[3].options.build_input[3] == "config/custom.texture_profiles")
assert(#execute_calls == 4)
assert(execute_calls[1][3] == "a/first_probe_preview.png")
assert(execute_calls[2][3] == "a/first_probe_report.json")
assert(execute_calls[3][3] == "z/last_probe_preview.png")
assert(execute_calls[4][3] == "z/last_probe_report.json")

execute_calls = {}

local probe_preview = commands[5]
assert(probe_preview.id == "lightbaker.show-probe-volume-preview")
assert(probe_preview.label == "Bake and Show Probe Volume Preview")
assert(probe_preview.query.selection.cardinality == "one")
assert(probe_preview.active({selection = single_probe_resource}))
texture_profiles = "/builtins/graphics/default.texture_profiles"
probe_preview.run({selection = single_probe_resource})
assert(#bob_calls == 4)
assert(save_calls == 4)
assert(bob_calls[4].options.build_input[1] == "examples/cornell/cornell.probevolume")
assert(bob_calls[4].options.build_input[2] == "builtins/graphics/default.texture_profiles")
assert(#execute_calls == 2)
assert(opened_files[2] == "/absolute/examples/cornell/cornell_probe_preview.png")

print("Verified lightmap and probe volume editor commands")
