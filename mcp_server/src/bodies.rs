//! The tools for whole bodies (combine_bodies, split_bodies, move_copy_bodies):
//! their parameters, the body references, and the reply text.

use std::path::Path;

use rmcp::{ErrorData as McpError, schemars};
use serde::Deserialize;

use crate::addin::proto;
use crate::files::is_absolute;
use crate::inspect::{IdRegistry, Kind, MM_PER_M};
use crate::mirror::{body_id, unique};
use crate::refgeom::{self, Shape};

/// The add-in's limit, for the bodies of a call and for the copies it makes in all.
const MAX_BODIES: usize = 500;

fn invalid(message: impl Into<String>) -> McpError {
    McpError::invalid_params(message.into(), None)
}

/// Whether a boss with this `merge` parameter makes a body of its own.
pub(crate) fn separate_body(merge: Option<bool>, cut: bool) -> Result<bool, McpError> {
    if cut && merge.is_some() {
        return Err(invalid("merge isn't for cuts"));
    }
    Ok(merge == Some(false))
}

/// For the reply about such a boss.
pub(crate) fn separate_text(merge: Option<bool>) -> &'static str {
    if merge == Some(false) {
        " as a separate body"
    } else {
        ""
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Deserialize, schemars::JsonSchema)]
#[serde(rename_all = "snake_case")]
pub enum Operation {
    /// Join the bodies into one; they must touch or overlap.
    Add,
    /// Cut the bodies out of main_body, using them up.
    Subtract,
    /// Keep only the volume all the bodies share.
    Common,
}

#[derive(Debug, Deserialize, schemars::JsonSchema)]
pub struct CombineParams {
    pub operation: Operation,
    /// The bodies, by inspect_model id ("body:1"): two or more to add or intersect; for
    /// subtract, the one or more to cut away.
    pub bodies: Vec<String>,
    /// Subtract only: the body that is cut and stays.
    #[serde(default)]
    pub main_body: Option<String>,
}

#[derive(Debug, Deserialize, schemars::JsonSchema)]
pub struct SplitParams {
    /// What to split with: "front", "top" or "right" (the default planes), a reference plane
    /// ("Plane1"), a face ("face:3"; a flat one cuts beyond its edges too) or a surface body
    /// ("body:4", which must reach right across what it splits).
    #[serde(default)]
    pub plane: Option<String>,
    /// Or a sketch ("Sketch3"), cutting along its normal both ways, e.g. a line or zigzag
    /// right across the body.
    #[serde(default)]
    pub sketch_name: Option<String>,
    /// The bodies to split, by inspect_model id ("body:1"). Defaults to every solid body it
    /// cuts.
    #[serde(default)]
    pub bodies: Vec<String>,
    /// Also save each piece as a part file in this folder (absolute path, must exist), named
    /// after the part: "bracket 1.SLDPRT", "bracket 2.SLDPRT", ... The files stay linked to this
    /// part, which must have been saved before; SolidWorks saves its file again too. Existing
    /// files are never replaced. Defaults to none.
    #[serde(default)]
    pub save_folder: Option<String>,
}

#[derive(Debug, Deserialize, schemars::JsonSchema)]
pub struct MoveCopyParams {
    /// The bodies, by inspect_model id ("body:1").
    pub bodies: Vec<String>,
    /// Move by [x, y, z] mm along the model axes. Give one kind of motion: this, rotate_deg,
    /// along or from_point.
    #[serde(default)]
    pub translate_mm: Option<[f64; 3]>,
    /// Turn by [x, y, z] degrees about the model axes' directions (right-hand rule) through
    /// rotate_about_mm. With more than one angle: about z first, then y, then x.
    #[serde(default)]
    pub rotate_deg: Option<[f64; 3]>,
    /// The model point to turn about. Defaults to the origin.
    #[serde(default)]
    pub rotate_about_mm: Option<[f64; 3]>,
    /// Move along a straight edge ("edge:7"), a sketch line ("line:3") or a reference axis
    /// ("Axis1") by distance_mm.
    #[serde(default)]
    pub along: Option<String>,
    /// With along: how far, from the line's start to its end; negative for the other way.
    #[serde(default)]
    pub distance_mm: Option<f64>,
    /// Move by the step from this vertex ("vertex:2") or sketch point ("point:5") to to_point,
    /// e.g. a corner of the body to the corner it belongs at.
    #[serde(default)]
    pub from_point: Option<String>,
    #[serde(default)]
    pub to_point: Option<String>,
    /// Leave the originals and make this many copies, each one step further. Without a move,
    /// the copies lie on the originals (e.g. to keep a body that a subtract uses up).
    /// Defaults to 0: move the bodies themselves.
    #[serde(default)]
    pub copies: u32,
}

fn body_ids(ids: &IdRegistry, bodies: &[String]) -> Result<Vec<Vec<u8>>, McpError> {
    let bodies = unique(bodies);
    if bodies.len() > MAX_BODIES {
        return Err(invalid(format!("at most {MAX_BODIES} bodies per call")));
    }
    bodies
        .iter()
        .enumerate()
        .map(|(i, b)| body_id(ids, b, &format!("body {}", i + 1)))
        .collect()
}

pub fn combine_request(
    ids: &IdRegistry,
    params: &CombineParams,
) -> Result<proto::CombineBodiesRequest, McpError> {
    let bodies = body_ids(ids, &params.bodies)?;
    let main_body = match (params.operation, &params.main_body) {
        (Operation::Subtract, Some(main)) => body_id(ids, main.trim(), "main_body")?,
        (Operation::Subtract, None) => {
            return Err(invalid("give main_body, the body to subtract from"));
        }
        (_, Some(_)) => {
            return Err(invalid(
                "main_body is only for subtract -- list all the bodies in `bodies`",
            ));
        }
        (_, None) => Vec::new(),
    };
    if bodies.contains(&main_body) {
        return Err(invalid(
            "main_body can't also be one of the bodies to subtract",
        ));
    }
    if bodies.is_empty() || (main_body.is_empty() && bodies.len() < 2) {
        return Err(invalid(
            "too few bodies -- give at least two to add or intersect, or one to subtract",
        ));
    }
    let operation = match params.operation {
        Operation::Add => proto::CombineOperation::Add,
        Operation::Subtract => proto::CombineOperation::Subtract,
        Operation::Common => proto::CombineOperation::Common,
    };
    Ok(proto::CombineBodiesRequest {
        operation: operation.into(),
        bodies,
        main_body,
    })
}

pub fn split_request(
    ids: &IdRegistry,
    params: &SplitParams,
) -> Result<proto::SplitBodiesRequest, McpError> {
    let sketch = params.sketch_name.as_deref().map(str::trim);
    let mut surface_body = Vec::new();
    let (surface, sketch_name) = match (params.plane.as_deref().map(str::trim), sketch) {
        (Some(plane), None) if Kind::of_id(plane) == Some(Kind::Body) => {
            surface_body = body_id(ids, plane, "plane")?;
            (None, String::new())
        }
        (Some(plane), None) => {
            let (r, shape) = refgeom::geometry_ref(ids, plane, "plane")?;
            if !matches!(shape, Shape::Surface | Shape::Feature) {
                return Err(invalid(format!(
                    "plane: {plane} isn't a plane or face -- give \"front\", \"top\" or \"right\", a \
                     face id (\"face:3\"), a reference plane (\"Plane1\") or a surface body (\"body:4\")"
                )));
            }
            (Some(r), String::new())
        }
        (None, Some(name)) if !name.is_empty() => (None, name.to_string()),
        _ => {
            return Err(invalid(
                "give plane or sketch_name to split with, one of them",
            ));
        }
    };
    let save_folder = params.save_folder.as_deref().map(str::trim);
    if let Some(folder) = save_folder
        && !(is_absolute(folder) && Path::new(folder).is_dir())
    {
        return Err(invalid(format!(
            "save_folder: {folder:?} isn't the absolute path of an existing folder"
        )));
    }
    Ok(proto::SplitBodiesRequest {
        surface,
        sketch_name,
        bodies: body_ids(ids, &params.bodies)?,
        surface_body,
        save_folder: save_folder.unwrap_or_default().to_string(),
    })
}

fn vec3(
    v: Option<[f64; 3]>,
    scale: impl Fn(f64) -> f64,
    what: &str,
) -> Result<proto::Vec3, McpError> {
    let v = v.unwrap_or_default();
    if v.iter().any(|c| !c.is_finite()) {
        return Err(invalid(format!("{what} must be finite numbers")));
    }
    let [x, y, z] = v.map(scale);
    Ok(proto::Vec3 { x, y, z })
}

pub fn move_request(
    ids: &IdRegistry,
    params: &MoveCopyParams,
) -> Result<proto::MoveCopyBodiesRequest, McpError> {
    let bodies = body_ids(ids, &params.bodies)?;
    if bodies.is_empty() {
        return Err(invalid("give the bodies to move or copy"));
    }
    if bodies.len().saturating_mul(params.copies as usize) > MAX_BODIES {
        return Err(invalid(format!(
            "at most {MAX_BODIES} copies per call in all (bodies x copies)"
        )));
    }
    let given = |v: Option<[f64; 3]>| v.is_some_and(|v| v != [0.0; 3]);
    let (moves, turns) = (given(params.translate_mm), given(params.rotate_deg));
    let along = params
        .along
        .as_deref()
        .map(|line| match refgeom::geometry_ref(ids, line, "along")? {
            (r, Shape::Edge | Shape::Segment | Shape::Feature) => Ok(r),
            _ => Err(invalid(format!(
                "along: {} isn't a line -- give a straight edge, a sketch line or a reference axis",
                line.trim()
            ))),
        })
        .transpose()?;
    let distance = params.distance_mm.unwrap_or_default();
    if !distance.is_finite() || along.is_some() != (distance != 0.0) {
        return Err(invalid("along and distance_mm (not 0) go together"));
    }
    let point = |point: &Option<String>, what: &str| {
        point
            .as_deref()
            .map(|p| match refgeom::geometry_ref(ids, p, what)? {
                (r, Shape::Point) => Ok(r),
                _ => Err(invalid(format!(
                    "{what}: {} isn't a point -- give a vertex (\"vertex:2\") or a sketch point (\"point:5\")",
                    p.trim()
                ))),
            })
            .transpose()
    };
    let from_point = point(&params.from_point, "from_point")?;
    let to_point = point(&params.to_point, "to_point")?;
    if from_point.is_some() != to_point.is_some()
        || (from_point.is_some() && from_point == to_point)
    {
        return Err(invalid(
            "give both from_point and to_point, two different points",
        ));
    }
    let motions = [moves, turns, along.is_some(), from_point.is_some()];
    let motions = motions.into_iter().filter(|m| *m).count();
    if motions > 1 {
        return Err(invalid(
            "give one of translate_mm, rotate_deg, along or from_point, not both -- one SolidWorks \
             feature does one of them: use two calls",
        ));
    }
    if motions == 0 && params.copies == 0 {
        return Err(invalid(
            "nothing to do -- give translate_mm, rotate_deg, along or from_point, or copies to \
             duplicate in place",
        ));
    }
    if params.rotate_about_mm.is_some() && !turns {
        return Err(invalid("rotate_about_mm needs rotate_deg"));
    }
    let meters = |v| v / MM_PER_M;
    Ok(proto::MoveCopyBodiesRequest {
        bodies,
        translate: Some(vec3(params.translate_mm, meters, "translate_mm")?),
        rotate: Some(vec3(params.rotate_deg, f64::to_radians, "rotate_deg")?),
        rotation_center: Some(vec3(params.rotate_about_mm, meters, "rotate_about_mm")?),
        copies: params.copies as i32,
        along,
        distance: distance / MM_PER_M,
        from_point,
        to_point,
    })
}

/// The given bodies, trimmed and once each, for error legends.
pub fn given(bodies: &[String]) -> Vec<String> {
    unique(bodies).into_iter().map(str::to_string).collect()
}

/// "created Combine1: subtracted body:2 from body:1. The part has 1 solid body. ..."
fn reply_text(reply: &proto::BodyFeatureResponse, what: &str) -> String {
    let count = match reply.body_count {
        1 => "1 solid body".to_string(),
        n => format!("{n} solid bodies"),
    };
    format!(
        "created {}: {what}. The part has {count}. Body, face and edge ids may have changed: \
         inspect_model again before using them.",
        reply.feature_name
    )
}

pub fn combine_text(params: &CombineParams, reply: &proto::BodyFeatureResponse) -> String {
    let bodies = unique(&params.bodies).join(", ");
    let what = match params.operation {
        Operation::Add => format!("joined {bodies}"),
        Operation::Subtract => format!(
            "subtracted {bodies} from {}",
            params.main_body.as_deref().unwrap_or_default().trim()
        ),
        Operation::Common => format!("kept what {bodies} have in common"),
    };
    reply_text(reply, &what)
}

pub fn split_text(params: &SplitParams, reply: &proto::BodyFeatureResponse) -> String {
    let bodies = match unique(&params.bodies) {
        b if b.is_empty() => "every solid body it cuts".to_string(),
        b => b.join(", "),
    };
    let tool = params.plane.as_ref().or(params.sketch_name.as_ref());
    let tool = tool.map(|t| t.trim()).unwrap_or_default();
    let mut text = reply_text(reply, &format!("split {bodies} with {tool}"));
    if !reply.saved_files.is_empty() {
        let files: Vec<String> = reply
            .saved_files
            .iter()
            .enumerate()
            .map(|(i, f)| format!("{}[{}] = {f}", reply.feature_name, i + 1))
            .collect();
        text += &format!(
            " Saved the pieces, linked to this part, whose own file SolidWorks saved too: {}.",
            files.join(", ")
        );
    }
    text
}

pub fn move_text(params: &MoveCopyParams, reply: &proto::BodyFeatureResponse) -> String {
    let bodies = unique(&params.bodies).join(", ");
    let what = match params.copies {
        0 => format!("moved {bodies}"),
        1 => format!("copied {bodies}"),
        n => format!("copied {bodies} {n} times"),
    };
    reply_text(reply, &what)
}

#[cfg(test)]
mod tests {
    use super::*;

    fn registry() -> (IdRegistry, String, String, String) {
        let mut ids = IdRegistry::default();
        ids.set_document("doc", "Part1");
        let a = ids.id_for(Kind::Body, b"a").unwrap();
        let b = ids.id_for(Kind::Body, b"b").unwrap();
        let edge = ids.id_for(Kind::Edge, b"edge").unwrap();
        (ids, a, b, edge)
    }

    fn combine(operation: Operation, bodies: &[&String], main: Option<&String>) -> CombineParams {
        CombineParams {
            operation,
            bodies: bodies.iter().map(|b| b.to_string()).collect(),
            main_body: main.cloned(),
        }
    }

    #[test]
    fn combine_roles() {
        let (ids, a, b, edge) = registry();
        let r = combine_request(&ids, &combine(Operation::Subtract, &[&b], Some(&a))).unwrap();
        assert_eq!(
            (r.main_body, r.bodies),
            (b"a".to_vec(), vec![b"b".to_vec()])
        );
        assert!(combine_request(&ids, &combine(Operation::Add, &[&a, &b], None)).is_ok());
        for bad in [
            combine(Operation::Subtract, &[&b], None),
            combine(Operation::Subtract, &[&a, &b], Some(&a)),
            combine(Operation::Subtract, &[], Some(&a)),
            combine(Operation::Add, &[&b], Some(&a)),
            combine(Operation::Add, &[&a, &a], None),
            combine(Operation::Common, &[&a, &edge], None),
        ] {
            assert!(combine_request(&ids, &bad).is_err(), "{bad:?}");
        }
    }

    #[test]
    fn split_needs_one_tool() {
        let (ids, a, b, edge) = registry();
        let p = |plane: Option<&str>, sketch: Option<&str>| SplitParams {
            plane: plane.map(str::to_string),
            sketch_name: sketch.map(str::to_string),
            bodies: vec![a.clone()],
            save_folder: None,
        };
        let r = split_request(&ids, &p(Some(&b), None)).unwrap();
        assert!(r.surface_body == b"b" && r.surface.is_none());
        let mut saved = p(Some("top"), None);
        for bad in ["pieces", "C:\\no\\such\\folder"] {
            saved.save_folder = Some(bad.into());
            assert!(split_request(&ids, &saved).is_err(), "{bad}");
        }
        assert!(
            split_request(&ids, &p(Some("top"), None))
                .unwrap()
                .surface
                .is_some()
        );
        let r = split_request(&ids, &p(None, Some(" Sketch2 "))).unwrap();
        assert!(r.sketch_name == "Sketch2" && r.surface.is_none() && r.bodies.len() == 1);
        for bad in [
            p(None, None),
            p(None, Some(" ")),
            p(Some("top"), Some("Sketch2")),
            p(Some(&edge), None),
            p(Some("origin"), None),
        ] {
            assert!(split_request(&ids, &bad).is_err(), "{bad:?}");
        }
    }

    #[test]
    fn moves_in_meters_and_radians() {
        let (mut ids, a, b, edge) = registry();
        let vertices = [b"v1", b"v2"].map(|v| ids.id_for(Kind::Vertex, v).unwrap());
        let p = |translate_mm, rotate_deg, rotate_about_mm, copies| MoveCopyParams {
            bodies: vec![a.clone()],
            translate_mm,
            rotate_deg,
            rotate_about_mm,
            copies,
            along: None,
            distance_mm: None,
            from_point: None,
            to_point: None,
        };
        let v = Some([0.0, 0.0, 90.0]);
        let r = move_request(&ids, &p(None, v, Some([10.0, 0.0, 0.0]), 2)).unwrap();
        assert!((r.rotate.unwrap().z - std::f64::consts::FRAC_PI_2).abs() < 1e-12);
        assert!((r.rotation_center.unwrap().x - 0.01).abs() < 1e-15 && r.copies == 2);
        assert!(
            (move_request(&ids, &p(v, None, None, 0))
                .unwrap()
                .translate
                .unwrap()
                .z
                - 0.09)
                .abs()
                < 1e-15
        );
        assert!(move_request(&ids, &p(None, None, None, 1)).is_ok());
        // The limit is on bodies x copies.
        let two = |copies| MoveCopyParams {
            bodies: vec![a.clone(), b.clone()],
            ..p(None, None, None, copies)
        };
        assert!(move_request(&ids, &two(250)).is_ok());
        assert!(move_request(&ids, &two(251)).is_err());
        let line = |along: &str, distance_mm| MoveCopyParams {
            along: Some(along.into()),
            distance_mm,
            ..p(None, None, None, 0)
        };
        let r = move_request(&ids, &line(&edge, Some(-5.0))).unwrap();
        assert!(r.along.is_some() && (r.distance + 0.005).abs() < 1e-15);
        assert!(move_request(&ids, &line(&edge, None)).is_err());
        assert!(move_request(&ids, &line("top", Some(5.0))).is_err());
        let points = |from: &str, to: Option<&str>, translate_mm| MoveCopyParams {
            from_point: Some(from.into()),
            to_point: to.map(str::to_string),
            ..p(translate_mm, None, None, 0)
        };
        let [v1, v2] = &vertices;
        assert!(move_request(&ids, &points(v1, Some(v2), None)).is_ok());
        for bad in [
            points(v1, None, None),
            points(v1, Some(v1), None),
            points(v1, Some(&edge), None),
            points(v1, Some(v2), v),
        ] {
            assert!(move_request(&ids, &bad).is_err(), "{bad:?}");
        }
        for bad in [
            p(None, None, None, 0),
            p(Some([0.0; 3]), None, None, 0),
            p(v, v, None, 0),
            p(v, None, v, 0),
            p(Some([f64::NAN, 0.0, 0.0]), None, None, 0),
            p(v, None, None, 501),
        ] {
            assert!(move_request(&ids, &bad).is_err(), "{bad:?}");
        }
    }

    #[test]
    fn merge_only_for_bosses() {
        assert!(separate_body(Some(false), false).unwrap());
        assert!(!separate_body(None, false).unwrap() && !separate_body(None, true).unwrap());
        assert!(separate_body(Some(false), true).is_err());
    }

    #[test]
    fn replies() {
        let reply = proto::BodyFeatureResponse {
            feature_name: "Combine1".into(),
            body_count: 1,
            saved_files: vec![],
        };
        let (_, a, b, _) = registry();
        let text = combine_text(&combine(Operation::Subtract, &[&b], Some(&a)), &reply);
        assert!(
            text.starts_with(&format!(
                "created Combine1: subtracted {b} from {a}. The part has 1 solid body."
            )),
            "{text}"
        );
    }
}
