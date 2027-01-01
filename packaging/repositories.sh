#!/bin/bash
set -euo pipefail
key=$(gpg --show-keys --with-colons docs/packages.asc | awk -F: '$1=="fpr"{print $10;exit}')
sign() { gpg --batch -u "$key" -o "$1.sig" --detach-sign "$1"; }
mkdir -p docs/{apt,rpm}
for arch in x86_64 aarch64; do
  dir=docs/arch/$arch
  mkdir -p "$dir"
  cp "input/wave-mixer-$version-1-$arch.pkg.tar.zst" "$dir/"
  cp "input/wave-mixer-$version-$arch.deb" docs/apt/
  cp "input/wave-mixer-$version-$arch.rpm" docs/rpm/
  (
    cd "$dir"
    sign *.pkg.tar.zst
    repo-add wave-mixer.db.tar.gz *.pkg.tar.zst
    for index in wave-mixer.db wave-mixer.files; do
      cp --remove-destination "$index.tar.gz" "$index"
      sign "$index"
      gpg --verify "$index.sig" "$index"
    done
  )
done
(
  cd docs/apt
  apt-ftparchive packages . > Packages
  gzip -nc Packages > Packages.gz
  apt-ftparchive release . > ../Release
  mv ../Release .
  gpg --batch -u "$key" --clearsign -o InRelease Release
  gpg --batch -u "$key" -ba -o Release.gpg Release
  gpg --verify InRelease
  sudo install -m644 ../packages.asc /tmp/wave-mixer.asc
  echo "deb [signed-by=/tmp/wave-mixer.asc] file:$PWD ./" > /tmp/wave-mixer.list
  options=(-o Dir::Etc::sourcelist=/tmp/wave-mixer.list -o Dir::Etc::sourceparts=- -o APT::Sandbox::User=root)
  sudo apt-get "${options[@]}" update
  apt-cache "${options[@]}" policy wave-mixer | grep -F "$version"
)
(
  cd docs/rpm
  rpmsign --define "_gpg_name $key" --define "__gpg /usr/bin/gpg" --addsign *.rpm
  rpm --dbpath "$RUNNER_TEMP/rpmdb" --import ../packages.asc
  rpm --dbpath "$RUNNER_TEMP/rpmdb" -K *.rpm
  createrepo_c .
  gpg --batch -u "$key" -ba -o repodata/repomd.xml.asc repodata/repomd.xml
  gpg --verify repodata/repomd.xml.asc repodata/repomd.xml
)
sed -Ei "s/[0-9]+[.][0-9]+[.][0-9]+/$version/g" docs/index.html
