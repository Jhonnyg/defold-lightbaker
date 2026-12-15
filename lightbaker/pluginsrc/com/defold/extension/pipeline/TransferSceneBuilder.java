// Copyright 2020-2026 The Defold Foundation
// Copyright 2014-2020 King
// Copyright 2009-2014 Ragnar Svensson, Christian Murray
// Licensed under the Defold License version 1.0 (the "License"); you may not use
// this file except in compliance with the License.
//
// You may obtain a copy of the License, together with FAQs at
// https://www.defold.com/license
//
// Unless required by applicable law or agreed to in writing, software distributed
// under the License is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
// CONDITIONS OF ANY KIND, either express or implied. See the License for the
// specific language governing permissions and limitations under the License.

package com.defold.extension.pipeline;

import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.util.Collections;
import java.util.HashMap;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.List;
import java.util.Set;

import com.defold.lightbaker.proto.LightbakerDDF.BakeMaterial;
import com.defold.lightbaker.proto.LightbakerDDF.BakeScene;
import com.dynamo.bob.Builder;
import com.dynamo.bob.BuilderParams;
import com.dynamo.bob.CompileExceptionError;
import com.dynamo.bob.Task;
import com.dynamo.bob.fs.IResource;
import com.dynamo.gamesys.proto.ModelProto.Material;
import com.dynamo.gamesys.proto.ModelProto.ModelDesc;
import com.dynamo.gamesys.proto.ModelProto.Texture;

/** Explicit Bob export. A .transferscene contains one project-relative collection path. */
@BuilderParams(name = "TransferScene", inExts = { ".transferscene" }, outExt = ".bakescene")
public class TransferSceneBuilder extends Builder {
    private static String collection(IResource owner) throws IOException, CompileExceptionError {
        String path = new String(owner.getContent(), StandardCharsets.UTF_8).trim();
        if (!path.startsWith("/") || !path.endsWith(".collection") || path.contains("\n")) {
            throw new CompileExceptionError(owner, 0, "Expected one /path/to/level.collection");
        }
        return path;
    }

    @Override
    public Task create(IResource input) throws IOException, CompileExceptionError {
        return createExport(input, SceneDiscovery.scanForTransfer(project, input, collection(input),
                Collections.emptyList(), Collections.emptyList()));
    }

    protected final Task createExport(IResource input, SceneDiscovery.Result scene)
            throws IOException, CompileExceptionError {
        Task.TaskBuilder task = Task.newBuilder(this).setName(params.name())
                .addInput(input).addOutput(input.changeExt(params.outExt()));
        for (IResource dependency : scene.getDependencies()) {
            task.addInput(dependency);
        }
        Set<String> meshes = new LinkedHashSet<>();
        Set<String> sources = new LinkedHashSet<>();
        for (SceneDiscovery.ModelReference ref : scene.getModelReferences()) {
            ModelDesc model = ModelExtractor.loadDescriptor(project, input, ref);
            if (meshes.add(model.getMesh())) {
                createSubTask(model.getMesh(), "transfer geometry", task);
            }
            sources.addAll(model.getTexturesList());
            sources.add(model.getMaterial());
            for (Material material : model.getMaterialsList()) {
                sources.add(material.getMaterial());
                for (Texture texture : material.getTexturesList()) {
                    sources.add(texture.getTexture());
                }
            }
        }
        for (String path : sources) {
            if (!path.isEmpty()) {
                task.addInput(project.getResource(path));
            }
        }
        return task.build();
    }

    @Override
    public void build(Task task) throws IOException, CompileExceptionError {
        IResource input = task.firstInput();
        String path = collection(input);
        SceneDiscovery.Result scene = SceneDiscovery.scanForTransfer(project, input, path,
                Collections.emptyList(), Collections.emptyList());
        task.output(0).setContent(assemble(task, path, scene).build().toByteArray());
    }

    protected final BakeScene.Builder assemble(Task task, String path, SceneDiscovery.Result scene)
            throws IOException, CompileExceptionError {
        IResource input = task.firstInput();
        List<ModelExtractor.ModelData> models = ModelExtractor.extract(
                project, input, Collections.emptyList(), scene, task);
        BakeScene result = BakeSceneAssembler.assembleSurfaceScene(
                project, input, path, Collections.emptyList(), scene, models, true);
        // Only merge repeated uses of the same slot and material properties.
        // Equal-looking slots may have different fixed-light shadow rules.
        BakeScene.Builder compact = result.toBuilder().clearMaterials();
        Map<BakeMaterial, Integer> ids = new HashMap<>();
        // Assign IDs on first primitive use. This keeps the ray sequence
        // independent of unused slots and the importer material table order.
        for (int i = 0; i < result.getMeshesCount(); ++i) {
            BakeMaterial material = result.getMaterials(result.getMeshes(i).getMaterialIndex());
            Integer id = ids.get(material);
            if (id == null) {
                id = ids.size();
                ids.put(material, id);
                compact.addMaterials(material);
            }
            compact.getMeshesBuilder(i).setMaterialIndex(id);
        }
        return compact;
    }
}
