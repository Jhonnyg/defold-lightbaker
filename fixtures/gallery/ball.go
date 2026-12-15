components {
  id: "model"
  component: "/fixtures/minimal/probe_receiver.model"
  scale { x: 0.46 y: 0.46 z: 0.46 }
}
components {
  id: "body"
  component: "/fixtures/gallery/ball.collisionobject"
}
components {
  id: "probes"
  component: "/lightbaker/assets/probe_volume_receiver.script"
  properties {
    id: "probevolume"
    value: "/fixtures/gallery/gallery.probevolumec"
    type: PROPERTY_TYPE_HASH
  }
}
