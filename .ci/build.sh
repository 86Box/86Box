#!/bin/sh
#
# 86Box    A hypervisor and IBM PC system emulator that specializes in
#          running old operating systems and software designed for IBM
#          PC systems and compatibles from 1981 through fairly recent
#          system designs based on the PCI bus.
#
#          This file is part of the 86Box distribution.
#
#          Jenkins build script.
#
#
# Authors: RichardG, <richardg867@gmail.com>
#
#          Copyright 2021-2026 RichardG.
#

#
# While this script was made for our Jenkins infrastructure, you can run it
# to produce Jenkins-like builds on your local machine by following these notes:
#
# - Run build.sh without parameters to see its usage
# - Any boolean CMake definitions (-D ...=ON/OFF) must be ON or OFF to ensure correct behavior
# - For Windows (MSYS MinGW) builds:
#   - Packaging requires 7-Zip on Program Files
#   - Packaging the Ghostscript DLL requires 32-bit and/or 64-bit Ghostscript on Program Files
# - For Linux builds:
#   - Only Debian and derivatives are supported
#   - dpkg and apt-get are called through sudo to manage dependencies; make sure those
#     are configured as NOPASSWD in /etc/sudoers if you're doing unattended builds
# - For macOS builds:
#   - A standard MacPorts installation is required, with the following macports.conf settings:
#       buildfromsource always
#       build_arch x86_64 (or arm64)
#       universal_archs (blank)
#       ui_interactive no
#       macosx_deployment_target 10.14 (for x86_64, or 11.0 for arm64)
#   - For universal building on Apple Silicon hardware, install native MacPorts on the default
#     /opt/local and Intel MacPorts on /opt/intel, then tell build.sh to build for "x86_64+arm64"
#   - port, sed and ln are called through sudo to manage dependencies; make sure those are
#     configured as NOPASSWD in /etc/sudoers if you're doing unattended builds
#   - Binaries are ad-hoc signed by default; specify a keychain name in ~/86box-keychain-name.txt
#     and password in ~/86box-keychain-password.txt to sign binaries with the first developer
#     certificate found inside that keychain
#   - Notarization uses credentials stored in the same keychain used for signing. To save these
#     credentials, you must find the keychain's file path, run notarytool store-credentials with
#     --keychain pointed at that path, and specify the profile name you passed to notarytool in
#     ~/86box-keychain-notarytool.txt
#   - The script returns exit code 50 if notarization fails or is not configured
#

# Define common functions.
alias is_windows='[ -n "$MSYSTEM" ]'
alias is_mac='uname -s | grep -q Darwin'

make_tar() {
	# Install dependencies.
	if ! which tar xz > /dev/null 2>&1
	then
		if which apt-get > /dev/null 2>&1
		then
			sudo apt-get update
			DEBIAN_FRONTEND=noninteractive sudo apt-get install -y tar xz-utils
			sudo apt-get clean
		elif which port > /dev/null 2>&1
		then
			sudo port selfupdate
			sudo port install gnutar xz
		fi
	fi

	# Use MacPorts gnutar (if installed) on macOS.
	which gnutar > /dev/null 2>&1 && local tar_cmd=gnutar || local tar_cmd=tar

	# Determine the best supported compression type.
	local compression_flag=
	local compression_ext=
	if which xz > /dev/null 2>&1
	then
		local compression_flag=-J
		local compression_ext=.xz
	elif which bzip2 > /dev/null 2>&1
	then
		local compression_flag=-j
		local compression_ext=.bz2
	elif which gzip > /dev/null 2>&1
	then
		local compression_flag=-z
		local compression_ext=.gz
	fi

	# Make tar verbose if requested.
	[ -n "$VERBOSE" ] && local compression_flag="$compression_flag -v"

	# tar is notorious for having many diverging implementations. For instance,
	# the flags we use to strip UID/GID metadata can be --owner/group (GNU),
	# --uid/gid (bsdtar) or even none at all (MSYS2 bsdtar). Account for such
	# flag differences by checking if they're mentioned on the help text.
	local ownership_flags=
	local tar_help=$("$tar_cmd" --help 2>&1)
	if echo $tar_help | grep -q -- --owner
	then
		local ownership_flags="--owner=0 --group=0"
	elif echo $tar_help | grep -q -- --uid
	then
		local ownership_flags="--uid 0 --gid 0"
	fi

	# Run tar.
	"$tar_cmd" -c $compression_flag -f "$1$compression_ext" $ownership_flags *
	return $?
}

# Download and extract sources separately, retrying incomplete transfers and
# keeping partially extracted sources out of the build cache.
download_source() {
	local url="$1"
	local source_dir="$2"
	local source_name=$(basename "$source_dir")
	local retry tmp_dir
	for retry in 0 5 10 20 40
	do
		sleep $retry
		tmp_dir=$(mktemp -d "$cache_dir/source.XXXXXX") || return 1
		echo "[-] Downloading sources from [$url]"
		if curl --fail --location --silent --show-error --connect-timeout 15 --max-time 120 \
			--output "$tmp_dir/source.tar.gz" "$url" &&
			tar zxf "$tmp_dir/source.tar.gz" -C "$tmp_dir" &&
			[ -d "$tmp_dir/$source_name" ] &&
			mv "$tmp_dir/$source_name" "$source_dir"
		then
			rm -rf "$tmp_dir"
			return 0
		fi
		rm -rf "$tmp_dir"
	done
	echo "[!] Source download or extraction failed for [$url]" >&2
	return 1
}

cache_dir="$HOME/86box-build-cache"
[ ! -d "$cache_dir" ] && mkdir -p "$cache_dir"
check_buildtag() {
	[ -z "$BUILD_TAG" -o "$BUILD_TAG" != "$(cat "$cache_dir/buildtag.$1" 2> /dev/null)" ]
	return $?
}
save_buildtag() {
	[ -n "$2" ] && local contents="$2" || local contents="$BUILD_TAG"
	echo "$contents" > "$cache_dir/buildtag.$1"
	return $?
}

mac_keychain() {
	keychain_name=$(cat ~/86box-keychain-name.txt)
	if [ -n "$keychain_name" ]
	then
		echo $keychain_name
		security list-keychains -d user -s $(security list-keychains -d user | grep -Fv "/$keychain_name" | sed -e s/\ \*\"//g) "$keychain_name"
		security unlock-keychain -p "$(cat ~/86box-keychain-password.txt)" "$keychain_name"
		return $?
	fi
}
mac_signidentity() {
	if keychain_name=$(mac_keychain)
	then
		if [ -n "$keychain_name" ]
		then
			cert_name=$(security find-identity -v -p codesigning "$keychain_name" | perl -nle 'print for /([0-9A-F]+) "Developer ID Application: /')
			if [ -n "$cert_name" ]
			then
				echo [-] Using signing certificate [$cert_name] in keychain [$keychain_name] >&2
				echo "--keychain $keychain_name -s $cert_name"
				return 0
			else
				err="Keychain [$keychain_name] has no developer certificate"
			fi
		else
			err="No keychain specified"
		fi
	else
		err="Keychain [$keychain_name] failed to unlock"
	fi
	echo [!] $err, falling back to ad-hoc signing >&2
	echo "-s -"
}
mac_sign() {
	# Every binary in the bundle is timestamped by a separate request to Apple's server,
	# and losing any of them fails the whole signing process, so retry if that happens.
	local sign_identity=$(mac_signidentity)
	local retry
	for retry in 0 5 10 20 40
	do
		[ $retry -ne 0 ] && echo [!] App bundle signing failed, retrying in $retry seconds
		sleep $retry
		arch -"$(uname -m)" codesign --force --deep $sign_identity -o runtime --entitlements src/mac/entitlements.plist --timestamp "$1" && return 0
	done
	return 1
}
mac_notarize() {
	is_mac || return 0
	if keychain_name=$(mac_keychain)
	then
		if [ -n "$keychain_name" ]
		then
			keychain_profile=$(cat ~/86box-keychain-notarytool.txt)
			if [ -n "$keychain_profile" ]
			then
				keychain_path=$(security list-keychains -d user | grep -F "/$keychain_name" | sed -e s/\ \*\"//g)
				if [ -n "$keychain_path" ]
				then
					echo [-] Notarizing with profile [$keychain_profile] in keychain [$keychain_name]
					if xcrun notarytool submit "$1" --keychain-profile "$keychain_profile" --keychain "$keychain_path" --no-wait
					then
						echo [-] Notarization submission successful
						return 0
					else
						err="Notarization submission failed"
					fi
				else
					err="File path for keychain [$keychain_name] not found"
				fi
			else
				err="No keychain profile specified"
			fi
		else
			err="No keychain specified"
		fi
	else
		err="Keychain [$keychain_name] failed to unlock"
	fi
	echo [!] $err, skipping notarization
	return 1
}

# Set common variables.
project=86Box
cwd=$(pwd)

# Parse arguments.
package_name=
arch=
tarball_name=
skip_archive=0
dep_report=0
strip=0
cmake_flags=
while [ $# -gt 0 ]
do
	case $1 in
		-b)
			shift
			package_name="$1"
			shift
			arch="$1"
			shift
			;;

		-n)
			shift
			skip_archive=1
			;;

		-p)
			shift

			# Check for lddtree and install it if required.
			which lddtree > /dev/null || DEBIAN_FRONTEND=noninteractive sudo apt-get -y install pax-utils

			# Handle AppImages.
			if echo "$1" | grep -q "://"
			then
				if ! wget -O treetemp.AppImage "$1" || ! chmod +x treetemp.AppImage
				then
					rm -f treetemp.AppImage
					exit 1
				fi
				set -- treetemp.AppImage
			fi
			case "$1" in
				*.AppImage)
					# Extract AppImage.
					rm -rf squashfs-root
					"./$1" --appimage-extract
					appdir=squashfs-root
					binary=
					;;

				*)
					appdir=archive_tmp
					binary="$1"
					;;
			esac
			[ -z "$binary" ] && binary="$appdir/usr/local/bin/$project" # default to main binary

			# Run lddtree with AppImage lib directories included in the search path.
			LD_LIBRARY_PATH=$(find "$(readlink -f "$appdir")" -type d -name lib -o -name lib64 | while read dir; do find "$dir" -type d; done | tr '\n' ':') \
				lddtree "$binary"
			status=$?
			[ $appdir = "squashfs-root" ] && rm -rf treetemp.AppImage squashfs-root
			exit $status
			;;

		-s)
			shift
			tarball_name="$1"
			shift
			;;

		-t)
			shift
			strip=1
			;;

		*)
			# Consume remaining arguments as CMake flags.
			while [ $# -gt 0 ]
			do
				if echo $1 | grep -q " "
				then
					cmake_flag="\"$1\""
				else
					cmake_flag="$1"
				fi
				if [ -z "$cmake_flags" ]
				then
					cmake_flags="$cmake_flag"
				else
					cmake_flags="$cmake_flags $cmake_flag"
				fi
				shift
			done
			;;
	esac
done
cmake_flags_extra=

# Check if mandatory arguments were specified.
if [ -z "$package_name" -a -z "$tarball_name" ] || [ -n "$package_name" -a -z "$arch" ]
then
	echo '[!] Usage: build.sh -b {package_name} {architecture} [-t] [cmake_flags...]'
	echo '           build.sh -s {source_tarball_name} [-t]'
	echo 'Dep. tree: build.sh -p [archive_tmp/path/to/binary]'
	exit 100
fi

# Switch to the repository root directory.
cd "$(dirname "$0")/.."

# Make source tarball if requested.
if [ -n "$tarball_name" ]
then
	echo [-] Making source tarball [$tarball_name]

	# Clean local tree of gitignored files.
	git clean -dfX

	# Recreate working directory if it was removed by git clean.
	[ ! -d "$cwd" ] && mkdir -p "$cwd"

	# Save current HEAD commit to VERSION.
	if [ $strip -eq 0 ]
	then
		git log --stat -1 > VERSION || rm -f VERSION
	fi

	# Archive source.
	make_tar "$cwd/$tarball_name.tar"
	status=$?

	# Check if the archival succeeded.
	if [ $status -ne 0 ]
	then
		echo [!] Tarball creation failed with status [$status]
		exit 1
	else
		echo [-] Source tarball [$tarball_name] created successfully
		[ -z "$package_name" ] && exit 0
	fi
fi

echo [-] Building [$package_name] for [$arch] with flags [$cmake_flags]

# Perform platform-specific setup.
cc_binary=gcc
strip_binary=strip
if is_windows
then
	# Switch into the correct MSYSTEM if required.
	msys=UCRT$arch
	[ ! -d "/$msys" ] && msys=MINGW$arch
	[ ! -d "/$msys" ] && msys=CLANG$arch
	if [ -d "/$msys" ]
	then
		if [ "$MSYSTEM" != "$msys" ]
		then
			# Call build with the correct MSYSTEM.
			echo [-] Switching to MSYSTEM [$msys]
			cd "$cwd"
			args=
			[ $strip -ne 0 ] && args="-t $args"
			[ $skip_archive -ne 0 ] && args="-n $args"
			CHERE_INVOKING=yes MSYSTEM="$msys" bash -lc 'exec "'"$0"'" -b "'"$package_name"'" "'"$arch"'" '"$args""$cmake_flags"
			exit $?
		fi
	else
		echo [!] No MSYSTEM for architecture [$arch]
		exit 2
	fi
	echo [-] Using MSYSTEM [$MSYSTEM]

	# Install dependencies only if we're in a new build and/or architecture.
	if check_buildtag "$MSYSTEM"
	then
		# Update databases and keyring only if we're in a new build.
		if check_buildtag pacmansync
		then
			# Update keyring as well, since the package signing keys sometimes change.
			echo [-] Updating package databases and keyring
			pacman -Sy --needed --noconfirm msys2-keyring

			# Save build tag to skip pacman sync/keyring later.
			save_buildtag pacmansync
		else
			echo [-] Not updating package databases and keyring again
		fi

		# Establish general dependencies.
		pkgs="git make"

		# Gather installed architecture-specific packages for updating.
		# This prevents outdated shared libraries, unmet dependencies
		# and potentially other issues caused by the fact pacman doesn't
		# update a package's dependencies unless explicitly told to.
		pkgs="$pkgs $(pacman -Quq | grep -E "^$MINGW_PACKAGE_PREFIX-")"

		# Establish architecture-specific dependencies.
		while read pkg rest
		do
			pkgs="$pkgs $MINGW_PACKAGE_PREFIX-$(echo "$pkg" | tr -d '\r')" # CR removal required
		done < .ci/dependencies_msys.txt

		# Install or update dependencies.
		echo [-] Installing dependencies through pacman
		if ! pacman -S --needed --noconfirm $pkgs
		then
			# Install packages individually if installing them all together failed.
			for pkg in $pkgs
			do
				pacman -S --needed --noconfirm "$pkg"
			done
		fi

		# Clean pacman cache when running under Jenkins to save disk space.
		[ "$CI" = "true" ] && rm -rf /var/cache/pacman/pkg

		# Save build tag to skip this later. Doing it here (once everything is
		# in place) is important to avoid potential issues with retried builds.
		save_buildtag "$MSYSTEM"
	else
		echo [-] Not installing dependencies again
	fi
elif is_mac
then
	# Handle universal building.
	if echo "$arch" | grep -q '+'
	then
		# Create temporary directory for merging app bundles.
		rm -rf archive_tmp_universal
		mkdir archive_tmp_universal

		# Build for each architecture.
		merge_src=
		for arch_universal in $(echo "$arch" | tr '+' ' ')
		do
			# Run build for the architecture.
			args=
			[ $strip -ne 0 ] && args="-t $args"
			zsh -lc 'exec "'"$0"'" -n -b "universal slice" "'"$arch_universal"'" '"$args""$cmake_flags"' '"$cmake_flags_extra"
			status=$?

			if [ $status -eq 0 ]
			then
				# Move app bundle to the temporary directory.
				app_bundle_name="archive_tmp/$(ls archive_tmp | grep '.app$')"
				mv "$app_bundle_name" "archive_tmp_universal/$arch_universal.app"
				status=$?

				# Merge app bundles.
				if [ -z "$merge_src" ]
				then
					# This is the first bundle, nothing to merge with.
					merge_src="$arch_universal"
				else
					# Merge previous bundle with this one.
					merge_dest="$merge_src+$arch_universal"
					echo [-] Merging app bundles [$merge_src] and [$arch_universal] into [$merge_dest]

					# Merge directory structures.
					(cd "archive_tmp_universal/$merge_src.app" && find . -type d && cd "../../archive_tmp_universal/$arch_universal.app" && find . -type d && cd ../..) | sort > "$cache_dir/universal_listing.txt"
					cat "$cache_dir/universal_listing.txt" | uniq | while IFS= read line
					do
						echo "> Directory: $line"
						mkdir -p "archive_tmp_universal/$merge_dest.app/$line"
					done

					# Create merged file listing.
					(cd "archive_tmp_universal/$merge_src.app" && find . -type f && cd "../../archive_tmp_universal/$arch_universal.app" && find . -type f && cd ../..) | sort > "$cache_dir/universal_listing.txt"

					# Copy files that only exist on one bundle.
					cat "$cache_dir/universal_listing.txt" | uniq -u | while IFS= read line
					do
						if [ -e "archive_tmp_universal/$merge_src.app/$line" ]
						then
							file_src="$merge_src"
						else
							file_src="$arch_universal"
						fi
						echo "> Only on [$file_src]: $line"
						cp -p "archive_tmp_universal/$file_src.app/$line" "archive_tmp_universal/$merge_dest.app/$line"
					done

					# Copy or lipo files that exist on both bundles.
					cat "$cache_dir/universal_listing.txt" | uniq -d | while IFS= read line
					do
						path1="archive_tmp_universal/$merge_src.app/$line"
						path2="archive_tmp_universal/$arch_universal.app/$line"
						dest="archive_tmp_universal/$merge_dest.app/$line"
						if cmp -s "$path1" "$path2"
						then
							echo "> Identical: $line"
						elif lipo -create -output "$dest" "$path1" "$path2" 2> /dev/null
						then
							echo "> Merged: $line"
							continue
						else
							echo "> Copied from [$merge_src]: $line"
						fi
						cp -p "$path1" "$dest"
					done

					# Merge symlinks.
					(cd "archive_tmp_universal/$merge_src.app" && find . -type l && cd "../../archive_tmp_universal/$arch_universal.app" && find . -type l && cd ../..) | sort > "$cache_dir/universal_listing.txt"
					cat "$cache_dir/universal_listing.txt" | uniq | while IFS= read line
					do
						# Get symlink destinations.
						other_link_dest=
						if [ -e "archive_tmp_universal/$merge_src.app/$line" ]
						then
							file_src="$merge_src"
							other_link_path="archive_tmp_universal/$arch_universal.app/$line"
							if [ -L "$other_link_path" ]
							then
								other_link_dest="$(readlink "$other_link_path")"
							elif [ -e "$other_link_path" ]
							then
								other_link_dest='[not a symlink]'
							fi
						else
							file_src="$arch_universal"
						fi
						link_dest="$(readlink "archive_tmp_universal/$file_src.app/$line")"
						link_path="archive_tmp_universal/$merge_dest.app/$line"

						# Warn if destinations differ.
						if [ -n "$other_link_dest" -a "$link_dest" != "$other_link_dest" ]
						then
							echo "> Symlink: $line => WARNING: different targets"

							# Attempt to lipo the diverging destinations in case they're libraries.
							if [ -L "archive_tmp_universal/$merge_src.app/$line" ] &&
							   [ -L "archive_tmp_universal/$arch_universal.app/$line" ] &&
							   [ "$(dirname "$link_dest")" = . -a "$(dirname "$other_link_dest")" = . ] &&
							   lipo -create -output "$link_path" "archive_tmp_universal/$merge_src.app/$line" "archive_tmp_universal/$arch_universal.app/$line" 2> /dev/null
							then
								echo ">> Merged: [$merge_src] $link_dest"
								echo ">> With: [$arch_universal] $other_link_dest"

								# Point the diverging destinations back at the merged library.
								for dest in "$link_dest" "$other_link_dest"
								do
									ln -s "$dest" "$link_path.tmp"
									real_dest="$(readlink -f "$link_path.tmp")"
									rm -f "$real_dest" "$link_path.tmp"
									ln -s "$(basename "$link_path")" "$real_dest"
								done
								continue
							else
								echo ">> Using: [$merge_src] $link_dest"
								echo ">> Other: [$arch_universal] $other_link_dest"
							fi
						else
							echo "> Symlink: $line => $link_dest"
						fi
						ln -s "$link_dest" "$link_path"
					done

					# Merge a subsequent bundle with this one.
					merge_src="$merge_dest"
				fi
			fi

			if [ $status -ne 0 ]
			then
				echo [!] Aborting universal build: [$arch_universal] failed with status [$status]
				exit $status
			fi
		done

		# Rename final app bundle.
		rm -rf archive_tmp
		mkdir archive_tmp
		mv "archive_tmp_universal/$merge_src.app" "$app_bundle_name"

		# Sign final app bundle.
		if ! mac_sign "$app_bundle_name" ||
		   ! codesign --verify --deep --strict --verbose=2 "$app_bundle_name"
		then
			echo [!] App bundle signing or verification failed
			exit 8
		fi

		# Create zip.
		echo [-] Creating artifact archive
		cd archive_tmp
		zip_name="$cwd/$package_name.zip"
		zip --symlinks -r "$zip_name" .
		status=$?

		# Check if the archival succeeded.
		if [ $status -ne 0 ]
		then
			echo [!] Artifact archive creation failed with status [$status]
			exit 7
		fi

		# Notarize the compressed app bundle.
		mac_notarize "$zip_name" && status=0 || status=50

		# All good.
		echo [-] Universal build of [$package_name] for [$arch] with flags [$cmake_flags] successful
		exit $status
	fi

	# Switch into the correct architecture if required.
	case $arch in
		x86_64) arch_mac="i386"; arch_cmd="x86_64";;
		*)	arch_mac="$arch"; arch_cmd="$arch";;
	esac
	if [ "$(arch)" != "$arch" -a "$(arch)" != "$arch_mac" ]
	then
		# Call build with the correct architecture.
		echo [-] Switching to architecture [$arch]
		cd "$cwd"
		args=
		[ $strip -ne 0 ] && args="-t $args"
		[ $skip_archive -ne 0 ] && args="-n $args"
		arch -"$arch_cmd" zsh -lc 'exec "'"$0"'" -b "'"$package_name"'" "'"$arch"'" '"$args""$cmake_flags"
		exit $?
	fi
	echo [-] Using architecture [$(arch)]

	# Locate the MacPorts prefix.
	macports="/opt/local"
	[ -e "/opt/$arch/bin/port" ] && macports="/opt/$arch"
	[ "$arch" = "x86_64" -a -e "/opt/intel/bin/port" ] && macports="/opt/intel"
	export PATH="$macports/bin:$macports/sbin:$macports/libexec/qt6/bin:$PATH"

	# Target the same macOS version as MacPorts if one is configured, as the C++ standard
	# library features used by Qt 6's headers depend on the version Qt was built for.
	macos_target=$(sed -nE 's/^macosx_deployment_target[[:space:]]+([0-9.]+).*/\1/p' "$macports/etc/macports/macports.conf")
	[ -n "$macos_target" ] && cmake_flags_extra="$cmake_flags_extra -D CMAKE_OSX_DEPLOYMENT_TARGET=$macos_target"

	# Enable MoltenVK.
	cmake_flags_extra="$cmake_flags_extra -D MOLTENVK=ON -D \"MOLTENVK_INCLUDE_DIR=$macports\""

	# Bundle the last MoltenVK release to support macOS 10.15 (x86_64) and 11 (arm64), as
	# 1.4.1 requires macOS 11 and 1.4.2 requires macOS 12. MacPorts only has the latest
	# version, which is also an official binary and thus ignores our deployment target.
	prefix="$cache_dir/moltenvk-1.4.0/MoltenVK"
	if [ ! -d "$prefix" ]
	then
		rm -rf "$cache_dir/moltenvk-"* # remove old versions
		mkdir -p "$(dirname "$prefix")"
		download_source https://github.com/KhronosGroup/MoltenVK/releases/download/v1.4.0/MoltenVK-macos.tar "$prefix" || exit 99
	fi
	cmake_flags_extra="$cmake_flags_extra -D \"MOLTENVK_LIB=$prefix/MoltenVK/dynamic/dylib/macOS/libMoltenVK.dylib\""

	# Enable libserialport.
	cmake_flags_extra="$cmake_flags_extra -D \"LIBSERIALPORT_ROOT=$macports\""

	# Install dependencies only if we're in a new build and/or MacPorts prefix.
	if check_buildtag "$(basename "$macports")"
	then
		# Install dependencies.
		echo [-] Installing dependencies through MacPorts
		sudo "$macports/bin/port" selfupdate

		# Patch Qt to enable Vulkan support. Qt 6.4 is used as it's the last version
		# to support macOS 10.14; 6.5 and newer require macOS 11 or later. MacPorts
		# can only have one version of Qt 6 installed at a time.
		qt6_portfile="$macports/var/macports/sources/rsync.macports.org/macports/release/tarballs/ports/aqua/qt64/Portfile"
		sudo sed -i -e 's/-no-feature-vulkan/-feature-vulkan/g' "$qt6_portfile"

		# Patch Qt to remove the Clang dependency, which is only used by tools we don't
		# need, as LLVM 17 takes long to build and fails to do so with newer SDKs. This
		# must not be done when using binary archives, as those do depend on Clang.
		if grep -qE '^buildfromsource[[:space:]]+always' "$macports/etc/macports/macports.conf"
		then
			sudo sed -i -e 's/port:clang-${llvm_version} //g' "$qt6_portfile"
			sudo sed -i -e 's/configure.env-append  *LLVM_INSTALL_DIR=.*/configure.args-append -no-feature-clang -no-feature-clangcpp/g' "$qt6_portfile"
			sudo sed -i -e 's/{lupdate qdoc}/{}/g' "$qt6_portfile"
		fi

		# Patch wget to remove libproxy support, as it depends on shared-mime-info which
		# fails to build for older targets, which we have to do despite wget only being
		# a host dependency. MacPorts issue 69406 strongly implies this will not be fixed.
		wget_portfile="$macports/var/macports/sources/rsync.macports.org/macports/release/tarballs/ports/net/wget/Portfile"
		sudo sed -i -e 's/--enable-libproxy/--disable-libproxy/g' "$wget_portfile"
		sudo sed -i -e 's/port:libproxy//g' "$wget_portfile"

		while :
		do
			# Keep live output while retaining port's exit status under POSIX sh.
			rm -f macports.status || exit 99
			(
				sudo "$macports/bin/port" install $(cat .ci/dependencies_macports.txt) 2>&1
				printf '%s\n' "$?" > macports.status
			) | tee macports.log
			port_status=$(cat macports.status) || exit 99
			rm -f macports.status

			# Check for port activation errors.
			stuck_dep=$(grep " cannot be built while another version of " macports.log | cut -d" " -f10)
			if [ -n "$stuck_dep" ]
			then
				# Deactivate the stuck dependency and try again.
				sudo "$macports/bin/port" -f deactivate "$stuck_dep"
				continue
			fi

			stuck_dep=$(grep " Please deactivate this port first, or " macports.log | cut -d" " -f5 | tr -d :)
			if [ -n "$stuck_dep" ]
			then
				# Activate the stuck dependency and try again.
				sudo "$macports/bin/port" -f activate "$stuck_dep"
				continue
			fi

			# Other failures must not reach CMake or save a successful build tag.
			if [ "$port_status" -ne 0 ]
			then
				sed -n 's/^Error: See \(.*\) for details\.$/\1/p' macports.log |
				while IFS= read -r port_log
				do
					if [ -f "$port_log" ]
					then
						echo "[-] End of $port_log"
						tail -n 300 "$port_log"
					fi
				done
				exit "$port_status"
			fi

			# Stop after a successful installation.
			break
		done

		# Remove MacPorts error detection log.
		rm -f macports.log

		# Save build tag to skip this later. Doing it here (once everything is
		# in place) is important to avoid potential issues with retried builds.
		save_buildtag "$(basename "$macports")"
	else
		echo [-] Not installing dependencies again
	fi
else
	# Determine Debian architecture.
	case $arch in
		x86_64)	arch_deb="amd64";;
		*)	arch_deb="$arch";;
	esac

	# Establish general dependencies.
	pkgs="cmake ninja-build pkg-config git wget p7zip-full wayland-protocols tar gzip file appstream qt6-translations-l10n python3-pip python3-venv squashfs-tools curl patchelf"
	if [ "$(dpkg --print-architecture)" = "$arch_deb" ]
	then
		pkgs="$pkgs build-essential"
	else
		# Add foreign architecture if required.
		if ! dpkg --print-foreign-architectures | grep -Fqx "$arch_deb"
		then
			sudo dpkg --add-architecture "$arch_deb"

			# Force an apt-get update.
			save_buildtag aptupdate "arch_$arch_deb"
		fi

		pkgs="$pkgs crossbuild-essential-$arch_deb"
	fi

	# Establish architecture-specific dependencies we don't want listed on the readme...
	pkgs="$pkgs linux-libc-dev:$arch_deb qt6-tools-dev:$arch_deb qt6-base-private-dev:$arch_deb"

	# ...and the ones we do want listed. Non-dev packages fill missing spots on the list.
	libpkgs=""
	longest_libpkg=0
	for pkg in libc6-dev libstdc++6 libopenal-dev libfreetype-dev libx11-dev libsdl3-dev libpng-dev librtmidi-dev qt6-declarative-dev libwayland-dev libevdev-dev libxkbcommon-x11-dev libglib2.0-dev libslirp-dev libaudio-dev libjack-jackd2-dev libpipewire-0.3-dev libsamplerate0-dev libsndio-dev libvdeplug-dev libfluidsynth-dev libvpx-dev libwebm-dev libopus-dev libsndfile1-dev libserialport-dev libvncserver-dev libzstd-dev libarchive-dev
	do
		libpkgs="$libpkgs $pkg:$arch_deb"
		length=$(echo -n $pkg | sed 's/-dev$//' | sed "s/-declarative$//" | wc -c)
		[ $length -gt $longest_libpkg ] && longest_libpkg=$length
	done

	# Determine toolchain architecture triplet.
	case $arch in
		arm64)	arch_triplet="aarch64-linux-gnu";;
		*)	arch_triplet="$arch-linux-gnu";;
	esac

	# Determine library directory name for this architecture.
	case $arch in
		*)	libdir="$arch_triplet";;
	esac

	# Create CMake cross toolchain file.
	toolchain_file="$cache_dir/toolchain.$arch_deb.cmake"
	cat << EOF > "$toolchain_file"
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR $arch)

set(CMAKE_AR $arch_triplet-ar)
set(CMAKE_ASM_COMPILER $arch_triplet-gcc)
set(CMAKE_C_COMPILER $arch_triplet-gcc)
set(CMAKE_CXX_COMPILER $arch_triplet-g++)
set(CMAKE_LINKER $arch_triplet-ld)
set(CMAKE_OBJCOPY $arch_triplet-objcopy)
set(CMAKE_RANLIB $arch_triplet-ranlib)
set(CMAKE_SIZE $arch_triplet-size)
set(CMAKE_STRIP $arch_triplet-strip)

set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)

set(ENV{PKG_CONFIG_PATH} "")
set(ENV{PKG_CONFIG_LIBDIR} "/usr/lib/$libdir/pkgconfig:/usr/share/$libdir/pkgconfig:/usr/share/pkgconfig")
EOF
	cc_binary="$arch_triplet-gcc"
	strip_binary="$arch_triplet-strip"

	# Install dependencies only if we're in a new build and/or architecture.
	if check_buildtag "$arch_deb"
	then
		# Install or update dependencies.
		echo [-] Installing dependencies through apt
		if check_buildtag aptupdate
		then
			sudo apt-get update

			# Save build tag to skip apt-get update later, unless a new architecture
			# is added to dpkg, in which case, this saved tag file gets replaced.
			save_buildtag aptupdate
		fi
		DEBIAN_FRONTEND=noninteractive sudo apt-get -y install $pkgs $libpkgs
		sudo apt-get clean

		# Save build tag to skip this later. Doing it here (once everything is
		# in place) is important to avoid potential issues with retried builds.
		save_buildtag "$arch_deb"
	else
		echo [-] Not installing dependencies again
	fi

	# Set up the Rust environment.
	[ ! -x "$HOME/.cargo/bin/cargo" ] && curl -sSf https://sh.rustup.rs | sh -s -- -y
	export PATH="$HOME/.cargo/bin:$PATH"
fi

# Set build thread count.
build_threads=$(cat ~/86box-build-threads.txt 2> /dev/null)
[ -z "$build_threads" ] && build_threads=$(is_mac && sysctl -n hw.logicalcpu || nproc)

# Build librashader library.
prefix="$cache_dir/librashader"
if [ ! -d "$prefix/.git" ]
then
	mkdir -p "$prefix"
	git -C "$prefix" init
	git -C "$prefix" remote add origin https://github.com/SnowflakePowered/librashader.git
	git -C "$prefix" fetch origin --depth=1 f810cdf6e856e5a5215b1e84a21c978bc3367f23
	git -C "$prefix" checkout f810cdf6e856e5a5215b1e84a21c978bc3367f23
fi
case $arch in
	64)		arch_rust="x86_64";;
	arm64 | ARM64)	arch_rust="aarch64";;
	*)		arch_rust="$arch";;
esac
if is_windows
then
	arch_rust="$arch_rust-pc-windows-gnu"
	case $MSYSTEM in
		CLANG*)	arch_rust="${arch_rust}llvm";;
	esac
elif is_mac
then
	arch_rust="$arch_rust-apple-darwin"
else
	arch_rust="$arch_rust-unknown-linux-gnu"
	rustup target add "$arch_rust"
	export CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=x86_64-linux-gnu-gcc CARGO_TARGET_AARCH64_UNKNOWN_LINUX_GNU_LINKER=aarch64-linux-gnu-gcc
fi
(cd "$prefix" && cargo build -j $build_threads -p librashader-capi --target "$arch_rust" --profile release --no-default-features --features runtime-vulkan) || exit 99
librashader_target="$prefix/target/$arch_rust/release"
if is_windows
then
	export CMAKE_LIBRARY_PATH="$librashader_target"
	cmake_flags_extra="$cmake_flags_extra -D LIBRASHADER_STATIC=ON -D LIBRASHADER_STATIC_FIND_LIB=ON"
fi

# Point CMake at the toolchain file.
[ -e "$toolchain_file" ] && cmake_flags_extra="$cmake_flags_extra -D \"CMAKE_TOOLCHAIN_FILE=$toolchain_file\""

# Clean workspace.
echo [-] Cleaning workspace
rm -rf build

# Add ARCH to skip the arch_detect process.
case $arch in
	64)	cmake_flags_extra="$cmake_flags_extra -D ARCH=x86_64";;
	ARM64)	cmake_flags_extra="$cmake_flags_extra -D ARCH=arm64";;
	*)	cmake_flags_extra="$cmake_flags_extra -D \"ARCH=$arch\"";;
esac

# Add git hash.
git_hash=$(git rev-parse --short HEAD 2> /dev/null)
if [ "$CI" = "true" ]
then
	# Backup strategy when running under Jenkins.
	[ -z "$git_hash" ] && git_hash=$(echo $GIT_COMMIT | cut -c 1-8)
elif [ -n "$git_hash" ]
then
	# Append + to denote a dirty tree.
	git diff --quiet 2> /dev/null || git_hash="$git_hash+"
fi
[ -n "$git_hash" ] && cmake_flags_extra="$cmake_flags_extra -D \"EMU_GIT_HASH=$git_hash\""

# Add copyright year.
year=$(date +%Y)
[ -n "$year" ] && cmake_flags_extra="$cmake_flags_extra -D \"EMU_COPYRIGHT_YEAR=$year\""

# Run CMake.
echo [-] Running CMake with flags [$cmake_flags $cmake_flags_extra]
eval cmake -G Ninja $cmake_flags $cmake_flags_extra -S . -B build
status=$?
if [ $status -ne 0 ]
then
	echo [!] CMake failed with status [$status]
	exit 3
fi

# Run actual build, unless we're running a dry build to precondition a node.
if [ "$BUILD_TAG" != "precondition" ]
then
	echo [-] Running build
	cmake --build build -j $build_threads
	status=$?
	if [ $status -ne 0 ]
	then
		echo [!] Build failed with status [$status]
		exit 4
	fi
else
	# Copy dummy binary into place.
	echo [-] Preconditioning build node
	mkdir -p build/src
	if is_windows
	then
		cp "$(which cp)" "build/src/$project.exe"
	elif is_mac
	then
		: # Special check during app bundle generation.
	else
		cp "$(which cp)" "build/src/$project"
	fi
fi
grep -qiE "^CMAKE_BUILD_TYPE:[^=]+=.*Debug.*" build/CMakeCache.txt && cmake_build_type=Debug || cmake_build_type=Release

# Determine architecture name for self-built library build directories.
case $arch in
	64)		arch_build="x86_64";;
	arm64 | ARM64)	arch_build="aarch64";;
	*)		arch_build="$arch";;
esac

# Create temporary directory for archival.
echo [-] Gathering archive files
rm -rf archive_tmp
mkdir archive_tmp
if [ ! -d "archive_tmp" ]
then
	echo [!] Archive directory creation failed
	exit 5
fi

# Download assets if we're making a release build.
git_repo=$(git remote get-url origin 2> /dev/null)
if [ "$CI" = "true" ]
then
	# Backup strategy when running under Jenkins.
	[ -z "$git_repo" ] && git_repo=$GIT_URL
fi
if grep -qiE "^BUILD_TYPE:[^=]+=release" build/CMakeCache.txt 2> /dev/null
then
	if [ -n "$git_repo" ]
	then
		echo [-] Downloading assets
		cd archive_tmp
		if ! git clone --depth 1 "$(dirname "$git_repo")/assets.git" assets
		then
			echo [!] Assets download failed
			exit 7
		fi
		# Remove dot directories (including .git) and top level files.
		rm -rf assets/.* 2> /dev/null
		rm -f assets/* 2> /dev/null
		cd ..
	fi
fi

# Build mdsx from the official repository, including on forks.
mdsx_repo="https://github.com/86Box/mdsx.git"
prefix="$cache_dir/mdsx"
if [ -e "$prefix/src/Makefile" ] &&
   [ "$(git -C "$prefix" config --local --get remote.origin.url 2>/dev/null)" = "$mdsx_repo" ]
then
	if ! check_buildtag mdsx
	then
		git -C "$prefix" clean -dfx
		git -C "$prefix" reset --hard HEAD
		for retry in 0 5 10 20 40
		do
			sleep $retry
			git -C "$prefix" pull && break
		done
		save_buildtag mdsx
	fi
else
	rm -rf "$prefix"
	for retry in 0 5 10 20 40
	do
		sleep $retry
		git clone --depth 1 "$mdsx_repo" "$prefix" && break
	done
fi
[ "$cmake_build_type" = "Debug" ] && debug_args=DEBUG=y || debug_args=
make -C "$prefix/src" -j $build_threads CC="$cc_binary" STRIP="$strip_binary" $debug_args || exit 99
find "$prefix/src" -name '*.[oa]' -delete
mv "$prefix/src/mdsx."* archive_tmp/ || exit 99

# Build libaaruformat library.
prefix="$cache_dir/libaaruformat"
if [ -e "$prefix/src/close.c" ]
then
	if ! check_buildtag libaaruformat
	then
		git -C "$prefix" clean -dfx
		git -C "$prefix" reset --recurse-submodules --hard HEAD
		for retry in 0 5 10 20 40
		do
			sleep $retry
			git -C "$prefix" pull && break
		done
		save_buildtag libaaruformat
	fi
else
	rm -rf "$prefix"
	for retry in 0 5 10 20 40
	do
		sleep $retry
		git clone --recurse-submodules --no-shallow-submodules --remote-submodules https://github.com/aaru-dps/libaaruformat.git "$prefix" && break
	done
fi
prefix_build="$prefix/build-$arch_build"
cmake -G Ninja -D AARU_BUILD_PACKAGE=ON -D "CMAKE_BUILD_TYPE=$cmake_build_type" \
	-D "CMAKE_TOOLCHAIN_FILE=$toolchain_file" -B "$prefix_build" -S "$prefix" || exit 99
cmake --build "$prefix_build" -j $build_threads || exit 99
find "$prefix_build" -name '*.[oa]' -delete
cp "$prefix_build/libaaruformat."* archive_tmp/ || exit 99

# Archive librashader library built earlier if applicable.
if ! is_windows
then
	src=$(echo "$librashader_target/liblibrashader_capi."??*)
	cp "$src" "archive_tmp/librashader.${src##*.}" || exit 99
fi

# Archive the executable and its dependencies.
# The executable should always be archived last for the check after this block.
status=0
if is_windows
then
	# Determine Program Files directory for Ghostscript and 7-Zip.
	# Manual checks because MSYS is bad at passing the ProgramFiles variables.
	pf="/c/Program Files"
	sevenzip="$pf/7-Zip/7z.exe"
	[ "$arch" = "32" -a -d "/c/Program Files (x86)" ] && pf="/c/Program Files (x86)"

	# Archive Ghostscript DLL from local official distribution installation.
	if [ "$arch" != "ARM64" -a "$arch" != "arm64" ]
	then
		for gs in "$pf"/gs/gs*.*.*
		do
			cp -p "$gs"/bin/gsdll*.dll archive_tmp/
		done
	fi

	# Archive executable, while also stripping it if requested.
	if [ $strip -ne 0 ]
	then
		"$strip_binary" -o "archive_tmp/$project.exe" "build/src/$project.exe"
		status=$?
	else
		mv "build/src/$project.exe" "archive_tmp/$project.exe"
		status=$?
	fi
elif is_mac
then
	cwd_root="$(pwd)"
	# Archive app bundle with libraries.
	[ $strip -ne 0 ] && cmake_flags_install="--strip" || cmake_flags_install=
	cmake --install build --prefix "$(pwd)/archive_tmp" $cmake_flags_install
	status=$?

	if [ $status -eq 0 ]
	then
		# Archive self-built libraries.
		mv "archive_tmp/mdsx.dylib" "archive_tmp/libaaruformat.dylib" "archive_tmp/librashader.dylib" "archive_tmp/"*".app/Contents/Frameworks/"

		# Archive assets.
		if [ -d archive_tmp/assets ]
		then
			data_dir="$(echo "archive_tmp/"*".app/Contents")"
			mkdir -p "$data_dir/Resources"
			mv archive_tmp/assets "$data_dir/Resources/assets"
		fi

		# Remove the code page conversion tables from ICU's data, as nothing uses them.
		for icudata in "archive_tmp/"*".app/Contents/Frameworks/libicudata."*".dylib"
		do
			[ -f "$icudata" -a ! -L "$icudata" ] || continue
			python3 .ci/trim_icu_data.py "$icudata" || echo [!] Failed to trim [$icudata]
		done

		# Sign app bundle, unless we're in an universal build.
		[ $skip_archive -eq 0 ] && mac_sign "archive_tmp/"*".app"
	elif [ "$BUILD_TAG" = "precondition" ]
	then
		# Continue with no app bundle on a dry build.
		status=0
	fi
else
	cwd_root="$(pwd)"

	# Build SDL with video systems (and dependencies) only if the SDL interface is used.
	grep -qiE "^QT:[^=]+=ON" build/CMakeCache.txt && sdl_ui=OFF || sdl_ui=ON

	# Build rtmidi without JACK support to remove the dependency on libjack, as
	# the Debian libjack is very likely to be incompatible with the system jackd.
	# Newer versions are ABI incompatible (moved from .7 to .8)
	prefix="$cache_dir/rtmidi-6.0.0"
	if [ ! -d "$prefix" ]
	then
		rm -rf "$cache_dir/rtmidi-"* # remove old versions
		download_source https://github.com/thestk/rtmidi/archive/refs/tags/6.0.0.tar.gz "$prefix" || exit 99
	fi
	prefix_build="$prefix/build-$arch_deb-$cmake_build_type"
	cmake -G Ninja -D RTMIDI_API_JACK=OFF -D "CMAKE_BUILD_TYPE=$cmake_build_type" -D "CMAKE_TOOLCHAIN_FILE=$toolchain_file" -D "CMAKE_INSTALL_PREFIX=$cwd_root/archive_tmp/usr" -S "$prefix" -B "$prefix_build" || exit 99
	cmake --build "$prefix_build" -j $build_threads || exit 99
	cmake --install "$prefix_build" || exit 99

	# Build FluidSynth without sound systems to remove the dependencies on libjack
	# and other sound system libraries. We don't output audio through FluidSynth.
	prefix="$cache_dir/fluidsynth-2.6.1"
	if [ ! -d "$prefix" ]
	then
		rm -rf "$cache_dir/fluidsynth-"* # remove old versions
		download_source https://github.com/FluidSynth/fluidsynth/archive/refs/tags/v2.6.1.tar.gz "$prefix" || exit 99
	fi
	sed -i -e 's/SndFile_WITH_EXTERNAL_LIBS/1/g' "$prefix/CMakeLists.txt" # patch to enable sf3 support with packaged libsndfile
	prefix_build="$prefix/build-$arch_deb-$cmake_build_type"
	cmake -G Ninja -D enable-jack=OFF -D enable-oss=OFF -D enable-sdl3=OFF -D enable-pulseaudio=OFF -D enable-pipewire=OFF -D enable-alsa=OFF \
		-D SndFile_WITH_EXTERNAL_LIBS=ON -D enable-aufile=OFF -D enable-dbus=OFF -D enable-network=OFF -D enable-ipv6=OFF -D enable-readline=OFF \
		-D enable-systemd=OFF -D "CMAKE_BUILD_TYPE=$cmake_build_type" -D "CMAKE_TOOLCHAIN_FILE=$toolchain_file" -D "CMAKE_INSTALL_PREFIX=$cwd_root/archive_tmp/usr" \
		-S "$prefix" -B "$prefix_build" || exit 99
	cmake --build "$prefix_build" -j $build_threads || exit 99
	cmake --install "$prefix_build" || exit 99

	# Build SDL for joystick support, with most components
	# disabled to remove the dependencies on PulseAudio and libdrm.
	prefix="$cache_dir/SDL3-3.4.18"
	if [ ! -d "$prefix" ]
	then
		rm -rf "$cache_dir/SDL"[23]-* # remove old versions
		download_source https://www.libsdl.org/release/SDL3-3.4.18.tar.gz "$prefix" || exit 99
	fi
	# Keep generated SDL headers under the source root for source_group(TREE).
	prefix_build="$prefix/build-$arch_deb-$cmake_build_type"
	sdl_ui=OFF
	cmake -G Ninja -D SDL_SHARED=ON -D SDL_STATIC=OFF \
		\
		-D SDL_AUDIO=OFF -D SDL_DUMMYAUDIO=OFF -D SDL_DISKAUDIO=OFF -D SDL_OSS=OFF -D SDL_ALSA=OFF \
		-D SDL_ALSA_SHARED=OFF -D SDL_JACK=OFF -D SDL_JACK_SHARED=OFF -D SDL_PIPEWIRE=OFF -D SDL_PIPEWIRE_SHARED=OFF \
		-D SDL_PULSEAUDIO=OFF -D SDL_PULSEAUDIO_SHARED=OFF -D SDL_SNDIO=OFF -D SDL_SNDIO_SHARED=OFF \
		\
		-D SDL_VIDEO=$sdl_ui -D SDL_X11=$sdl_ui -D SDL_X11_SHARED=$sdl_ui -D SDL_WAYLAND=$sdl_ui -D SDL_WAYLAND_SHARED=$sdl_ui \
		-D SDL_WAYLAND_LIBDECOR=$sdl_ui -D SDL_WAYLAND_LIBDECOR_SHARED=$sdl_ui -D SDL_RPI=OFF -D SDL_VIVANTE=OFF \
		-D SDL_VULKAN=OFF -D SDL_KMSDRM=$sdl_ui -D SDL_KMSDRM_SHARED=$sdl_ui -D SDL_OFFSCREEN=$sdl_ui -D SDL_RENDER=$sdl_ui \
		-D SDL_GPU=OFF -D SDL_DIALOG=OFF -D SDL_OPENGL=$sdl_ui -D SDL_OPENGLES=OFF \
		\
		-D SDL_UNIX_CONSOLE_BUILD=ON -D SDL_TEST_LIBRARY=OFF -D SDL_TESTS=OFF \
		\
		-D SDL_JOYSTICK=ON -D SDL_HIDAPI_JOYSTICK=ON -D SDL_VIRTUAL_JOYSTICK=ON \
		\
		-D SDL_CAMERA=OFF -D SDL_HAPTIC=OFF -D SDL_POWER=OFF -D SDL_SENSOR=OFF -D SDL_TRAY=OFF \
		\
		-D "CMAKE_BUILD_TYPE=$cmake_build_type" -D "CMAKE_TOOLCHAIN_FILE=$toolchain_file" -D "CMAKE_INSTALL_PREFIX=$cwd_root/archive_tmp/usr" \
		-S "$prefix" -B "$prefix_build" || exit 99
	cmake --build "$prefix_build" -j $build_threads || exit 99
	cmake --install "$prefix_build" || exit 99

	# Workaround for Qt 6 on ancient distros without GLVND: build a shim listing
	# the two GLVND libs (and the compatibility libGL which may be absent on
	# some environments) as auxiliary filtees, which the dynamic linker loads if
	# present and skips if not. AppImageBuilder.yml then points the two GLVND
	# dependencies to this shim, which cannot be named after any of them, as the
	# host's GLVND libGL would then pick it up instead of the real libGLX.
	echo | "$cc_binary" -shared -nostdlib -o "archive_tmp/usr/lib/libglshim.so" -Wl,-soname,libglshim.so \
		-Wl,--auxiliary=libGLX.so.0 -Wl,--auxiliary=libOpenGL.so.0 -Wl,--auxiliary=libGL.so.1 -x c -

	# Archive self-built libraries.
	mv "archive_tmp/mdsx.so" "archive_tmp/libaaruformat.so" "archive_tmp/librashader.so" "archive_tmp/usr/lib/"

	# Archive readme with library package versions.
	echo Libraries used to compile this $arch build of $project: > archive_tmp/README
	dpkg-query -f '${Package} ${Version}\n' -W $libpkgs | sed "s/-dev / /" | sed "s/-declarative//" | while IFS=" " read pkg version
	do
		for i in $(seq $(expr $longest_libpkg - $(echo -n $pkg | wc -c)))
		do
			echo -n " " >> archive_tmp/README
		done
		echo $pkg $version >> archive_tmp/README
	done

	# Archive metadata.
	project_id=$(ls src/unix/assets/*.*.xml | head -1 | grep -oP '/\K([^/]+)(?=\.[^\.]+\.[^\.]+$)')
	metainfo_base=archive_tmp/usr/share/metainfo
	mkdir -p "$metainfo_base"
	cp -p "src/unix/assets/$project_id."*".xml" "$metainfo_base/$project_id.appdata.xml"
	applications_base=archive_tmp/usr/share/applications
	mkdir -p "$applications_base"
	cp -p "src/unix/assets/$project_id.desktop" "$applications_base/"

	# Archive icons.
	icon_base=archive_tmp/usr/share/icons/hicolor
	for icon_size in src/unix/assets/[0-9]*x[0-9]*
	do
		icon_dir="$icon_base/$(basename "$icon_size")"
		mkdir -p "$icon_dir"
		cp -rp "$icon_size" "$icon_dir/apps"
	done
	project_icon=$(find "$icon_base/"[0-9]*x[0-9]*/* -type f -name '*.png' -o -name '*.svg' | head -1 | grep -oP '/\K([^/]+)(?=\.[^\.]+$)')

	# Archive assets.
	if [ -d archive_tmp/assets ]
	then
		data_dir="archive_tmp/usr/local/share/$project"
		mkdir -p "$data_dir"
		mv archive_tmp/assets "$data_dir/assets"
	fi

	# Archive executable, while also stripping it if requested.
	mkdir -p archive_tmp/usr/local/bin
	if [ $strip -ne 0 ]
	then
		"$strip_binary" -o "archive_tmp/usr/local/bin/$project" "build/src/$project"
		status=$?
	else
		mv "build/src/$project" "archive_tmp/usr/local/bin/$project"
		status=$?
	fi
fi

# Check if the executable strip/move succeeded.
if [ $status -ne 0 ]
then
	echo [!] Executable strip/move failed with status [$status]
	exit 6
fi

# Stop if artifact archive creation was disabled.
if [ $skip_archive -ne 0 ]
then
	echo [-] Skipping artifact archive creation
	exit 0
fi

# Produce artifact archive.
echo [-] Creating artifact archive
if is_windows
then
	# Create zip.
	cd archive_tmp
	"$sevenzip" a -y "$(cygpath -w "$cwd")\\$package_name.zip" *
	status=$?
elif is_mac
then
	# Create zip.
	cd archive_tmp
	zip_name="$cwd/$package_name.zip"
	zip --symlinks -r "$zip_name" .
	status=$?
else
	# Determine AppImage runtime architecture.
	case $arch in
		arm64)	arch_appimage="aarch64";;
		*)	arch_appimage="$arch";;
	esac

	# Get version for AppImage metadata.
	project_version=$(grep -oP '#define\s+EMU_VERSION\s+"\K([^"]+)' "build/src/include/"*"/version.h" 2> /dev/null)
	[ -z "$project_version" ] && project_version=unknown
	build_num=$(grep -oP '#define\s+EMU_BUILD_NUM\s+\K([0-9]+)' "build/src/include/"*"/version.h" 2> /dev/null)
	[ -n "$build_num" -a "$build_num" != "0" ] && project_version="$project_version-b$build_num"

	# Generate modified AppImage metadata to suit build requirements.
	cat << EOF > AppImageBuilder-generated.yml
# This file is automatically generated by .ci/build.sh and will be
# overwritten if edited. Please edit .ci/AppImageBuilder.yml instead.
EOF
	while IFS= read line
	do
		# Skip blank or comment lines.
		echo "$line" | grep -qE '^(#|$)' && continue

		# Parse "# if OPTION:TYPE=VALUE" CMake condition lines.
		condition=$(echo "$line" | grep -oP '# if \K(.+)')
		if [ -n "$condition" ]
		then
			# Skip line if the condition is not matched.
			grep -qiE "^$condition" build/CMakeCache.txt || continue
		fi

		# Copy line.
		echo "$line" >> AppImageBuilder-generated.yml
	done < .ci/AppImageBuilder.yml

	# Download appimage-builder if necessary.
	appimage_builder_commit=22fefa298f9cee922a651a6f65a46fe0ccbfa34e # from issue 376
	appimage_builder_dir="$cache_dir/appimage-builder-$appimage_builder_commit"
	if [ ! -x "$appimage_builder_dir/bin/appimage-builder" ]
	then
		rm -rf "$cache_dir/appimage-builder-"* # remove old versions
		python3 -m venv "$appimage_builder_dir" # venv to solve some Debian setuptools headaches
		"$appimage_builder_dir/bin/pip" install -U "git+https://github.com/AppImageCrafters/appimage-builder.git@$appimage_builder_commit" 'setuptools<81'
	fi

	# Symlink appimage-builder global cache directory.
	rm -rf appimage-builder.AppImage appimage-builder-cache "$project-"*".AppImage" # also remove any dangling AppImages which may interfere with the renaming process
	mkdir -p "$cache_dir/appimage-builder-cache"
	ln -s "$cache_dir/appimage-builder-cache" appimage-builder-cache

	# Work around appimage-builder issue in newer Debian.
	touch "$HOME/.cargo/bin/apt-key"
	chmod +x "$HOME/.cargo/bin/apt-key"

	# Run appimage-builder from the virtual environment created above.
	# --appdir is a workaround for appimage-builder issue 270 reported by us.
	for retry in 1 2 3 4 5
	do
		project="$project" project_id="$project_id" project_version="$project_version" project_icon="$project_icon" libdir="$libdir" arch_deb="$arch_deb" \
			arch_appimage="$arch_appimage" appimage_path="$cwd/$package_name.AppImage" "$appimage_builder_dir/bin/appimage-builder" \
			--recipe AppImageBuilder-generated.yml --appdir "$(grep -oP '^\s+path: \K(.+)' AppImageBuilder-generated.yml)"
		status=$?
		[ $status -eq 0 ] && break
	done

	# Remove appimage-builder binary on failure, just in case it's corrupted.
	[ $status -ne 0 ] && rm -f "$appimage_builder_binary"
fi

# Check if the archival succeeded.
if [ $status -ne 0 ]
then
	echo [!] Artifact archive creation failed with status [$status]
	exit 7
fi

# Notarize the compressed app bundle if we're on macOS.
mac_notarize "$zip_name" && status=0 || status=50

# All good.
echo [-] Build of [$package_name] for [$arch] with flags [$cmake_flags] successful
exit $status
