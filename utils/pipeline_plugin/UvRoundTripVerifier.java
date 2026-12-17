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

import com.dynamo.bob.pipeline.ModelUtil;
import com.dynamo.bob.pipeline.Modelimporter.Mesh;
import com.dynamo.bob.pipeline.Modelimporter.Scene;

import java.nio.file.Files;
import java.nio.file.Path;
import java.util.Objects;

/** Check the geometry as seen by Bob, independently of the baker's glTF reader. */
public final class UvRoundTripVerifier {
    private static void require(boolean valid, String message) {
        if (!valid) {
            throw new IllegalStateException(message);
        }
    }

    private static Scene read(String path) throws Exception {
        return ModelUtil.loadScene(Files.readAllBytes(Path.of(path)), path, null, null);
    }

    // Vertex IDs can change at chart boundaries. Compare indexed triangle corners.
    private static void verifyMesh(Mesh original, Mesh generated) {
        require(original.material.name.equals(generated.material.name), "Material slot changed");
        require(original.indices.length == generated.indices.length, "Triangle count changed");
        require(generated.texCoords1 != null && generated.texCoords1NumComponents == 2,
                "Missing lightmap coordinates");
        for (int i = 0; i < original.indices.length; ++i) {
            int a = original.indices[i];
            int b = generated.indices[i];
            for (int axis = 0; axis < 3; ++axis) {
                require(original.positions[a * 3 + axis] == generated.positions[b * 3 + axis], "Position changed");
                require(original.normals[a * 3 + axis] == generated.normals[b * 3 + axis], "Normal changed");
            }
            for (int axis = 0; axis < 2; ++axis) {
                require(original.texCoords0[a * 2 + axis] == generated.texCoords0[b * 2 + axis], "UV0 changed");
                float uv = generated.texCoords1[b * 2 + axis];
                require(uv >= 0 && uv <= 1, "UV1 outside the atlas");
            }
        }
    }

    public static void main(String[] args) throws Exception {
        Scene original = read(args[0]);
        try {
            Scene generated = read(args[1]);
            try {
                require(original.images.length == generated.images.length, "Image count changed");
                for (int i = 0; i < original.images.length; ++i) {
                    require(Objects.equals(original.images[i].uri, generated.images[i].uri), "Texture URI changed");
                }
                require(original.models.length == generated.models.length, "Model count changed");
                for (int i = 0; i < original.models.length; ++i) {
                    Mesh[] a = original.models[i].meshes;
                    Mesh[] b = generated.models[i].meshes;
                    require(a.length == b.length, "Mesh count changed");
                    for (int j = 0; j < a.length; ++j) {
                        verifyMesh(a[j], b[j]);
                    }
                }
            } finally {
                ModelUtil.unloadScene(generated);
            }
        } finally {
            ModelUtil.unloadScene(original);
        }
    }
}
