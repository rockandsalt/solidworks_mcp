//! Checks an STL before SolidWorks imports it. A facet with a blank normal
//! makes it open a message box, which blocks every call until someone clicks
//! OK, and a large mesh outlasts the request timeout. Whether the mesh is closed
//! is SolidWorks' to say: its own exports have corners partway along a
//! neighbor's edge, so counting edges refuses good files (docs/notes/files.md).

type Normal = [f32; 3];

/// Each facet's normal.
fn normals(data: &[u8]) -> Result<Vec<Normal>, String> {
    // By size: a binary file's header can start with "solid" too.
    if let Some(count) = data.get(80..84) {
        let count = u32::from_le_bytes([count[0], count[1], count[2], count[3]]);
        if data.len() as u64 == 84 + 50 * u64::from(count) {
            let float = |b: &[u8]| f32::from_le_bytes([b[0], b[1], b[2], b[3]]);
            return Ok(data[84..]
                .chunks_exact(50)
                .map(|t| [float(t), float(&t[4..]), float(&t[8..])])
                .collect());
        }
    }
    let damaged = || "it isn't a whole STL file (cut off or damaged?)".to_string();
    let text = std::str::from_utf8(data).map_err(|_| damaged())?;
    let mut words = text.split_ascii_whitespace();
    let mut normals = Vec::new();
    let mut corners = 0;
    while let Some(word) = words.next() {
        let normal = word.eq_ignore_ascii_case("normal");
        if normal || word.eq_ignore_ascii_case("vertex") {
            let mut next = || words.next()?.parse::<f32>().ok();
            let (Some(x), Some(y), Some(z)) = (next(), next(), next()) else {
                return Err(damaged());
            };
            if normal {
                normals.push([x, y, z]);
            } else {
                corners += 1;
            }
        }
    }
    if corners != 3 * normals.len() {
        return Err(damaged());
    }
    Ok(normals)
}

/// Why the STL can't be imported, if it can't.
pub fn check(data: &[u8], max_triangles: usize) -> Result<(), String> {
    let normals = normals(data)?;
    if normals.is_empty() {
        return Err("it has no triangles".into());
    }
    if normals.len() > max_triangles {
        return Err(format!(
            "it has {} triangles, and SolidWorks takes too long to import more than \
             {max_triangles} -- use a coarser mesh",
            normals.len()
        ));
    }
    let blank = normals.iter().filter(|&&n| n == [0.0; 3]).count();
    if blank > 0 {
        return Err(format!(
            "{blank} of its {} triangles have a blank normal (0 0 0), which stops SolidWorks with a \
             message box -- export it again with normals",
            normals.len()
        ));
    }
    Ok(())
}

#[cfg(test)]
pub mod tests {
    use super::*;

    const P: [[f32; 3]; 4] = [[0., 0., 0.], [1., 0., 0.], [0., 1., 0.], [0., 0., 1.]];
    const FACES: [[usize; 3]; 4] = [[0, 2, 1], [0, 1, 3], [0, 3, 2], [1, 2, 3]];

    /// A tetrahedron's first `faces` faces as a binary STL.
    pub fn binary(faces: usize) -> Vec<u8> {
        let mut data = b"solid".to_vec();
        data.resize(80, 0);
        data.extend((faces as u32).to_le_bytes());
        for face in &FACES[..faces] {
            // Any direction will do: SolidWorks only minds a blank one.
            for c in [0f32, 0., 1.] {
                data.extend(c.to_le_bytes());
            }
            for c in face.iter().flat_map(|&i| P[i]) {
                data.extend(c.to_le_bytes());
            }
            data.extend([0; 2]);
        }
        data
    }

    fn ascii(faces: usize) -> String {
        let mut text = "solid t\n".to_string();
        for face in &FACES[..faces] {
            text += "facet normal 0 0 1\nouter loop\n";
            for &i in face {
                text += &format!("vertex {:e} {} -{}\n", P[i][0], P[i][1], P[i][2]);
            }
            text += "endloop\nendfacet\n";
        }
        text + "endsolid t\n"
    }

    #[test]
    fn whole_files_pass() {
        assert_eq!(check(&binary(4), 4), Ok(()));
        assert_eq!(check(ascii(4).as_bytes(), 4), Ok(()));
    }

    #[test]
    fn blank_normals_size_and_damage_are_refused() {
        let text = ascii(4).replacen("normal 0 0 1", "normal 0 -0 0", 1);
        let mut blank = binary(4);
        blank[84..96].fill(0);
        for data in [text.into_bytes(), blank] {
            let err = check(&data, 4).unwrap_err();
            assert!(err.contains("1 of its 4 triangles have a blank"), "{err}");
        }
        assert!(check(&binary(4), 3).unwrap_err().contains("4 triangles"));
        assert!(check(&binary(0), 4).unwrap_err().contains("no triangles"));
        let whole = binary(4);
        assert!(check(&whole[..whole.len() - 1], 4).is_err());
        assert!(check(ascii(4).replacen("vertex", "", 1).as_bytes(), 4).is_err());
        assert!(check(b"solid\nfacet normal 1 2\n", 4).is_err());
    }
}
