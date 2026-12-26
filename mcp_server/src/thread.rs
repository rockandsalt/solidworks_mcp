//! The cut_thread tool: its parameters, thread sizes as SolidWorks' profiles
//! name them, and the reply text.

use rmcp::{ErrorData as McpError, schemars};
use serde::Deserialize;

use crate::addin::proto;
use crate::inspect::{IdRegistry, Kind, MM_PER_M, mm, round};

const MM_PER_INCH: f64 = 25.4;

fn invalid(message: impl Into<String>) -> McpError {
    McpError::invalid_params(message.into(), None)
}

#[derive(Debug, Default, Deserialize, schemars::JsonSchema)]
pub struct ThreadParams {
    /// The full circular edge where the thread starts, by inspect_model id ("edge:7"): the end of
    /// a shaft or the mouth of a hole.
    pub edge: String,
    /// Size with pitch, e.g. "M10x1.5", or inch with threads per inch: "1/4-20", "#10-24".
    pub size: String,
    /// Thread length from the edge, in mm. Defaults to the longest possible: the whole cylinder,
    /// less one pitch at a shoulder or a blind hole's bottom.
    #[serde(default)]
    pub length_mm: Option<f64>,
    /// Defaults to false.
    #[serde(default)]
    pub left_handed: bool,
}

/// A thread size: its name in SolidWorks' profiles, nominal diameter and pitch in mm.
#[derive(Debug, PartialEq)]
pub struct Size {
    name: String,
    inch: bool,
    nominal: f64,
    pitch: f64,
}

fn number(text: &str) -> Option<f64> {
    let v: f64 = text.trim().parse().ok()?;
    (v.is_finite() && v > 0.0).then_some(v)
}

/// "0.25", "1/4", "1 1/8", "1-1/8" or "#10", in inches.
fn inches(text: &str) -> Option<f64> {
    if let Some(gauge) = text.strip_prefix('#') {
        return Some(0.060 + 0.013 * f64::from(gauge.parse::<u8>().ok()?));
    }
    let Some((top, bottom)) = text.split_once('/') else {
        return number(text);
    };
    let (whole, top) = match top.rsplit_once([' ', '-']) {
        Some((whole, top)) => (number(whole)?, top),
        None => (0.0, top),
    };
    Some(whole + number(top)? / number(bottom)?)
}

fn parse_size(text: &str) -> Option<Size> {
    let text = text.trim();
    if let Some(metric) = text.strip_prefix(['M', 'm']) {
        let (nominal, pitch) = metric.split_once(['x', 'X', '×'])?;
        let (nominal, pitch) = (number(nominal)?, number(pitch)?);
        return Some(Size {
            // The profiles write "M6x1.0", "M8x1.25": {:?} keeps the ".0".
            name: format!("M{nominal}x{pitch:?}"),
            inch: false,
            nominal,
            pitch,
        });
    }
    let (diameter, tpi) = text.rsplit_once('-')?;
    let diameter = diameter.trim().trim_end_matches('"');
    let (nominal, tpi) = (inches(diameter)?, number(tpi)?);
    let name = if diameter.starts_with('#') {
        format!("{diameter}-{tpi}")
    } else {
        format!("{nominal:.4}-{tpi}")
    };
    Some(Size {
        name,
        inch: true,
        nominal: nominal * MM_PER_INCH,
        pitch: MM_PER_INCH / tpi,
    })
}

pub fn request(
    ids: &IdRegistry,
    params: &ThreadParams,
) -> Result<(proto::CutThreadRequest, Size), McpError> {
    let edge = params.edge.trim();
    if !matches!(Kind::of_id(edge), Some(Kind::Edge)) {
        return Err(invalid(format!(
            "edge: {edge:?} isn't an edge id -- give one like \"edge:7\" from inspect_model (what=\"edges\")"
        )));
    }
    let edge_persist_id = ids.persist_id(edge).ok_or_else(|| {
        invalid(ids.unknown_id(edge, "inspect_model", "call inspect_model for current ones"))
    })?;
    let size = parse_size(&params.size).ok_or_else(|| {
        invalid(format!(
            "size: {:?} isn't a thread size with its pitch -- write it like \"M10x1.5\", \"1/4-20\" \
             or \"#10-24\"",
            params.size
        ))
    })?;
    let length = match params.length_mm {
        Some(l) if !(l.is_finite() && l > 0.0) => {
            return Err(invalid(format!("length_mm must be more than 0, got {l}")));
        }
        other => other.unwrap_or(0.0) / MM_PER_M,
    };
    Ok((
        proto::CutThreadRequest {
            edge_persist_id,
            inch: size.inch,
            size: size.name.clone(),
            pitch: size.pitch / MM_PER_M,
            length,
            left_handed: params.left_handed,
        },
        size,
    ))
}

/// "created Thread1: M10x1.5 external thread, 20 mm long, on a 10 mm diameter shaft."
pub fn reply_text(params: &ThreadParams, size: &Size, reply: &proto::CutThreadResponse) -> String {
    let (side, place) = if reply.internal {
        ("internal", "in a")
    } else {
        ("external", "on a")
    };
    let what = if reply.internal { "hole" } else { "shaft" };
    let hand = if params.left_handed {
        "left-handed "
    } else {
        ""
    };
    let diameter = mm(reply.diameter);
    let mut text = format!(
        "created {}: {} {hand}{side} thread, {} mm long, {place} {diameter} mm diameter {what}.",
        reply.feature_name,
        size.name,
        mm(reply.length),
    );
    // The profile is cut at the cylinder's own diameter, whatever the size. An
    // ISO 68-1 / UN internal thread's minor diameter is nominal - 1.0825 P.
    let expected = if reply.internal {
        size.nominal - 1.0825 * size.pitch
    } else {
        size.nominal
    };
    if (diameter - expected).abs() > size.pitch / 2.0 {
        text += &format!(
            " Note: {} belongs {place} {what} of about {} mm, so this one won't fit a standard part.",
            size.name,
            round(expected, 2)
        );
    }
    text
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn sizes_are_named_like_the_profiles() {
        for (given, name, nominal, pitch) in [
            ("M10x1.5", "M10x1.5", 10.0, 1.5),
            (" m6X1 ", "M6x1.0", 6.0, 1.0),
            ("M2.5x0.45", "M2.5x0.45", 2.5, 0.45),
            ("1/4-20", "0.2500-20", 6.35, 1.27),
            ("0.25-20", "0.2500-20", 6.35, 1.27),
            ("1-1/8-7", "1.1250-7", 28.575, 25.4 / 7.0),
            ("1 1/8\"-7", "1.1250-7", 28.575, 25.4 / 7.0),
            ("2-4.5", "2.0000-4.5", 50.8, 25.4 / 4.5),
            ("#10-24", "#10-24", 4.826, 25.4 / 24.0),
        ] {
            let size = parse_size(given).unwrap_or_else(|| panic!("{given}"));
            assert_eq!(size.name, name);
            assert!((size.nominal - nominal).abs() < 1e-9, "{given}: {size:?}");
            assert!((size.pitch - pitch).abs() < 1e-9, "{given}: {size:?}");
        }
        for bad in [
            "", "M10", "10", "M10x0", "Mx1", "1/0-20", "#-24", "M10x-1", "1/4",
        ] {
            assert_eq!(parse_size(bad), None, "{bad}");
        }
    }

    #[test]
    fn reply_notes_a_cylinder_that_does_not_suit_the_size() {
        let text = |internal, diameter_mm: f64| {
            reply_text(
                &ThreadParams::default(),
                &parse_size("M10x1.5").unwrap(),
                &proto::CutThreadResponse {
                    feature_name: "Thread1".into(),
                    internal,
                    diameter: diameter_mm / MM_PER_M,
                    length: 0.02,
                },
            )
        };
        assert_eq!(
            text(false, 10.0),
            "created Thread1: M10x1.5 external thread, 20 mm long, on a 10 mm diameter shaft."
        );
        assert!(!text(true, 8.5).contains("Note"));
        assert!(text(true, 10.0).contains("in a hole of about 8.38 mm"));
        assert!(text(false, 8.0).contains("on a shaft of about 10 mm"));
    }
}
