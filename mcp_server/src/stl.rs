//! Checks an STL before SolidWorks imports it. A blank normal, an ASCII file
//! with "normal" in its name or bytes after a binary file's triangles block
//! it, and so every call, until someone steps in, and a large mesh outlasts
//! the request timeout. Whether the mesh is closed is SolidWorks' to say: its
//! own exports have corners partway along a neighbor's edge, so counting edges
//! refuses good files (docs/notes/files.md).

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
    let damaged = || {
        "it isn't a whole STL file (cut off, damaged, or with extra bytes at the end?)".to_string()
    };
    // Text has no zero byte, a binary file of the wrong size always does.
    if data.contains(&0) {
        return Err(damaged());
    }
    let text = String::from_utf8_lossy(data).to_ascii_lowercase();
    let is_name = |line: &&str, word| line.split_ascii_whitespace().next() == Some(word);
    if let Some(name) = text.lines().find(|line| is_name(line, "solid"))
        && let Some(word) = ["normal", "vertex"].iter().find(|w| name.contains(**w))
    {
        return Err(format!(
            "its name (the first line, after \"solid\") contains \"{word}\", which SolidWorks takes \
             for part of the mesh -- change that line to just \"solid\", in a copy of the file"
        ));
    }
    // The name at the end does no harm.
    let mut words = text
        .lines()
        .filter(|line| !is_name(line, "solid") && !is_name(line, "endsolid"))
        .flat_map(str::split_ascii_whitespace);
    let mut normals = Vec::new();
    let mut corners = 0;
    while let Some(word) = words.next() {
        let normal = word == "normal";
        if normal || word == "vertex" {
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
    let blank = normals
        .iter()
        .filter(|&&n| n == [0.0; 3] || n.iter().any(|c| !c.is_finite()))
        .count();
    if blank > 0 {
        return Err(format!(
            "{blank} of its {} triangles have a blank normal (0 0 0 or not a number), which \
             stops SolidWorks with a message box -- export it again with normals",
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

    fn named(start: &[u8], end: &[u8]) -> Vec<u8> {
        let text = ascii(4);
        let facets = &text["solid t".len()..text.len() - "t\n".len()];
        [b"solid ", start, facets.as_bytes(), end].concat()
    }

    #[test]
    fn names_solidworks_reads_as_mesh_are_refused() {
        for name in [&b"facet block"[..], b"caf\xe9", b""] {
            assert_eq!(check(&named(name, name), 4), Ok(()), "{name:?}");
        }
        assert_eq!(check(&named(b"t", b"normal vertex"), 4), Ok(()));
        for name in ["normal bracket", "Normalized", "my_vertex.1"] {
            let err = check(&named(name.as_bytes(), b"t"), 4).unwrap_err();
            assert!(err.contains("its name"), "{name}: {err}");
        }
    }

    #[test]
    fn blank_normals_size_and_damage_are_refused() {
        let text = ascii(4).replacen("normal 0 0 1", "normal 0 -0 0", 1);
        let mut blank = binary(4);
        blank[84..96].fill(0);
        let mut nan = binary(4);
        nan[84..88].copy_from_slice(&f32::NAN.to_le_bytes());
        for data in [text.into_bytes(), blank, nan] {
            let err = check(&data, 4).unwrap_err();
            assert!(err.contains("1 of its 4 triangles have a blank"), "{err}");
        }
        assert!(check(&binary(4), 3).unwrap_err().contains("4 triangles"));
        assert!(check(&binary(0), 4).unwrap_err().contains("no triangles"));
        let whole = binary(4);
        for data in [&whole[..whole.len() - 1], &[&whole[..], &[0; 2]].concat()] {
            let err = check(data, 4).unwrap_err();
            assert!(err.contains("isn't a whole STL"), "{err}");
        }
        assert!(check(ascii(4).replacen("vertex", "", 1).as_bytes(), 4).is_err());
        assert!(check(b"solid\nfacet normal 1 2\n", 4).is_err());
    }
}
