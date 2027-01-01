#!/bin/bash -e

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

# read arguments
opts=$(getopt \
  --longoptions help,target:,setup,force,no-unity,window-system:,solution-name:,workspace-dir: \
  --name "$(basename "$0")" \
  --options "" \
  -- "$@"
)

eval set --$opts

Target="linux-gcc-debug"
NoUnity=""
WindowSystem=""
RequestedWindowSystem=""
SolutionName=""
WorkspaceDir=""


while [[ $# -gt 0 ]]; do
  case "$1" in
    --help)
      echo "Usage: $(basename $0) [--setup] [--target <preset>] [--no-unity] [--window-system <auto|x11|wayland>] [--solution-name <name>] [--workspace-dir <dir>]"
      echo "  --setup          Run first time setup. This installs dependencies (for the selected window system) and makes sure the git repository is setup correctly."
      echo "  --force          Auto confirm any prompts during setup"
      echo "  --target         CMake preset to use (e.g., linux-gcc-debug, linux-clang-dev). Default: linux-gcc-debug"
      echo "  --no-unity       Disable unity builds. This might help to improve code completion in various editors"
      echo "  --window-system  Build for x11 or wayland. With auto, the one that is currently running is used. Default: auto. Same as the CMake variable EZ_LINUX_WINDOW_SYSTEM"
      echo "  --solution-name  Custom solution name"
      echo "  --workspace-dir  Custom workspace directory (outputs to Workspace/<dir> and Workspace/<dir>-output)"
      exit 0
      ;;

    --target)
      Target=$2
      shift 2
      ;;

    --setup)
      Setup=true
      shift 1
      ;;

    --force)
      Force=true
      shift 1
      ;;

    --no-unity)
      NoUnity="-DEZ_ENABLE_FOLDER_UNITY_FILES=OFF"
      shift 1
      ;;

    --window-system)
      RequestedWindowSystem=${2,,}
      if [[ ! $RequestedWindowSystem =~ ^(auto|x11|wayland)$ ]]; then
        >&2 echo "--window-system is set to '$2', but has to be 'auto', 'x11' or 'wayland'."
        exit 1
      fi
      WindowSystem="-DEZ_LINUX_WINDOW_SYSTEM=$2"
      shift 2
      ;;

    --solution-name)
      SolutionName=$2
      shift 2
      ;;

    --workspace-dir)
      WorkspaceDir=$2
      shift 2
      ;;


    *)
      break
      ;;
  esac
done

if [ ! -f "/etc/issue" ]; then
	>&2 echo "/etc/issue does not exist. Failed distribution detection"
	exit 1
fi

Issue=$(cat /etc/issue)

UbuntuPattern="Ubuntu ([0-9][0-9])"
MintPattern="Linux Mint ([0-9][0-9])"
DebianPattern="Debian GNU/Linux ([0-9][0-9])"

if [[ $Issue =~ $UbuntuPattern ]]; then
  Distribution="Ubuntu"
  Version=${BASH_REMATCH[1]}
elif [[ $Issue =~ $MintPattern ]]; then
  Distribution="Mint"
  Version=${BASH_REMATCH[1]}
elif [[ $Issue =~ $DebianPattern ]]; then
  Distribution="Debian"
  Version=${BASH_REMATCH[1]}
else
  ISSUE=$(cat /etc/os-release | grep ^NAME | cut -d'"' -f2)
  if [[ $ISSUE = "Arch Linux" ]]; then
    Distribution="Arch"
    Version="Rolling-Release"
  fi
fi

# This requires a 'sort' that supports '-V'
verlte() {
    [  "$1" = "`echo -e "$1\n$2" | sort -V | head -n1`" ]
}

verlt() {
    [ "$1" = "$2" ] && return 1 || verlte $1 $2
}

# Prints the window system to install packages for, either 'x11' or 'wayland'.
# Uses the same rules as ez_select_linux_window_system() in ezUtilsWayland.cmake.
select_window_system() {
  local sessionType=${XDG_SESSION_TYPE,,}

  if [[ $RequestedWindowSystem = "x11" || $RequestedWindowSystem = "wayland" ]]; then
    echo $RequestedWindowSystem
    return
  fi

  # These presets always build for X11, unless specified otherwise.
  if [[ -z $RequestedWindowSystem && $Target = linux-steam-* ]]; then
    echo "x11"
    return
  fi

  # sudo removes the variables that identify a Wayland session, but usually keeps DISPLAY. Therefore ask for the session of the actual user.
  if [[ -z $sessionType && -n $SUDO_UID ]]; then
    local sessionId=$(loginctl show-user "$SUDO_UID" -p Display --value 2>/dev/null)
    if [[ -n $sessionId ]]; then
      sessionType=$(loginctl show-session "$sessionId" -p Type --value 2>/dev/null)
    fi
  fi

  if [[ $sessionType = "x11" || $sessionType = "wayland" ]]; then
    echo $sessionType
  elif [[ -n $WAYLAND_DISPLAY ]]; then
    # Has to be checked first, DISPLAY is usually set on Wayland as well (XWayland).
    echo "wayland"
  else
    echo "x11"
  fi
}

SetupWindowSystem=$(select_window_system)

PACKAGE_MANAGER=apt
INSTALL_COMMAND=install
FORCE_INSTALL=-y
if [ "$Distribution" = "Ubuntu" -a \( "$Version" = "22" -o "$Version" = "24" -o "$Version" = "25" -o "$Version" = "26" \) ] || [ "$Distribution" = "Mint" -a \( "$Version" = "21" -o "$Version" = "22" -o "$Version" = "27" \) ] || [ "$Distribution" = "Debian" -a "$Version" = "13" ]; then
  # Some X11 packages are needed on Wayland as well. OpenXR requires libx11-dev, libxrandr-dev and libxxf86vm-dev, the Vulkan renderer and the editor libxcb1-dev.
  packages=(cmake build-essential ninja-build libx11-dev libxcb1-dev libxrandr-dev libxxf86vm-dev libvulkan-dev uuid-dev mold libfreetype-dev libxkbcommon-dev liblttng-ust-dev lttng-tools)

  if [ "$SetupWindowSystem" = "wayland" ]; then
    packages+=(libwayland-dev wayland-protocols pkg-config)
  else
    packages+=(libxinerama-dev libxcursor-dev libxi-dev)
  fi

  # The Jinja2 copy bundled with OpenXR is incompatible with the MarkupSafe version installed on Mint.
  # A system Jinja2 takes precedence over the bundled copy and matches the installed MarkupSafe.
  if [ "$Distribution" = "Mint" ]; then
    packages+=(python3-jinja2)
  fi

  if [ "$Distribution" = "Ubuntu" -a \( "$Version" = "24" -o "$Version" = "25" -o "$Version" = "26" \) ] || [ "$Distribution" = "Mint" -a \( "$Version" = "22" -o "$Version" = "27" \) ] || [ "$Distribution" = "Debian" -a "$Version" = "13" ]; then
    packages+=(libtinfo6)
  else
    packages+=(libtinfo5)
  fi
elif [[ $Distribution = "Arch" ]]; then
    PACKAGE_MANAGER=pacman
    INSTALL_COMMAND=-Sy
    FORCE_INSTALL=--noconfirm
    packages=(ncurses cmake ninja libx11 libxcb libxrandr libxxf86vm vulkan-headers vulkan-icd-loader mold base-devel freetype2 lttng-ust libxkbcommon)

    if [ "$SetupWindowSystem" = "wayland" ]; then
      packages+=(wayland wayland-protocols pkgconf)
    else
      packages+=(libxinerama libxcursor libxi)
    fi
else
  >&2 echo "Your Distribution or Distribution version is not supported by this script"
  >&2 echo "Currently supported are:"
  >&2 echo "  * Ubuntu 22"
  >&2 echo "  * Ubuntu 24"
  >&2 echo "  * Ubuntu 26"
  >&2 echo "  * Linux Mint 21"
  >&2 echo "  * Linux Mint 22"
  >&2 echo "  * Linux Mint 27"
  >&2 echo "  * Arch Linux"
  >&2 echo "Yours is: $Issue"

  exit 1
fi

if [ "$Setup" = true ]; then
  if [[ $PACKAGE_MANAGER = "apt" ]]; then
    qtVer=$(apt list qt6-base-dev 2>/dev/null | grep -o "6\.[0-9]*\.[0-9]")
  else
    qtVer=$(pacman -Ss qt6-base 2>/dev/null | grep -o "6\.[0-9]*\.[0-9]")
  fi
  echo $qtVer

  if verlt $qtVer "6.3.0"; then
    >&2 echo -e "\033[0;33mYour distributions package manager does not provide Qt 6.3.0 or newer. Please install Qt manually."
    >&2 echo -e "See https://ezengine.net/pages/docs/build/build-linux.html#automatic-setup for details.\033[0m"
  else
    if [[ $Distribution = "Arch" ]]; then
      packages+=(qt6-base qt6-svg)
    else
      packages+=(qt6-base-dev libqt6svg6-dev qt6-base-private-dev)
    fi
  fi

  if [[ $PACKAGE_MANAGER = "apt" ]]; then
    packages+=(clang libomp-dev gcc g++)
  else
    # Arch already supplies GCC through base-devel.
    packages+=(clang openmp)
  fi

  git submodule update --init
  echo "Installing the packages to build for $SetupWindowSystem. Use --window-system <x11|wayland> to select a different window system."
  echo "Attempting to install the following packages through the package manager:"
  echo ${packages[@]}
  if [ "$Force" = true ]; then
    sudo $PACKAGE_MANAGER $INSTALL_COMMAND $FORCE_INSTALL ${packages[@]}
  else
    sudo $PACKAGE_MANAGER $INSTALL_COMMAND ${packages[@]}
  fi

  echo -e "\nSetup complete. Run the script again without --setup to configure CMake."
  exit 0
fi

CMAKE_ARGS=("--preset" "${Target}" $NoUnity $WindowSystem)

if [ -n "$SolutionName" ]; then
  CMAKE_ARGS+=("-DEZ_SOLUTION_NAME:STRING=${SolutionName}")
fi

# Set custom output directories to avoid conflicts between different workspaces
if [ -n "$WorkspaceDir" ]; then
  echo "Using custom workspace directory: Workspace/$WorkspaceDir"
  CMAKE_ARGS+=("-B" "$SCRIPT_DIR/Workspace/$WorkspaceDir")
  CMAKE_ARGS+=("-DEZ_OUTPUT_DIRECTORY_DLL:PATH=$SCRIPT_DIR/Workspace/$WorkspaceDir-output/Bin")
  CMAKE_ARGS+=("-DEZ_OUTPUT_DIRECTORY_LIB:PATH=$SCRIPT_DIR/Workspace/$WorkspaceDir-output/Lib")
  echo "Custom output directories: Workspace/$WorkspaceDir-output/"
fi

echo ""
echo "Running cmake ${CMAKE_ARGS[@]}"
echo ""
cmake "${CMAKE_ARGS[@]}"

# Determine build directory for ninja hint
if [ -n "$WorkspaceDir" ]; then
  BUILD_DIR="Workspace/$WorkspaceDir"
else
  BUILD_DIR="Workspace/${Target}"
fi
echo -e "\nRun 'ninja -C $BUILD_DIR' to build"
