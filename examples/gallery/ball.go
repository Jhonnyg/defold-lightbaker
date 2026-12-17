components {
  id: "model"
  component: "/examples/cornell/probe_receiver.model"
}
components {
  id: "body"
  component: "/examples/gallery/ball.collisionobject"
}
components {
  id: "probes"
  component: "/lightbaker/assets/probe_volume_receiver.script"
  properties {
    id: "probevolume"
    value: "/examples/gallery/gallery.probevolumec"
    type: PROPERTY_TYPE_HASH
  }
}
