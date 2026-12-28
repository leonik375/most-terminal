EAPI=8

inherit cmake desktop optfeature xdg

DESCRIPTION="Qt connection manager for SSH, SFTP and supervised MCP sessions"
HOMEPAGE="https://github.com/leonik375/most-terminal"
SRC_URI="${P}.tar.xz"

LICENSE="GPL-3+"
SLOT="0"
KEYWORDS="amd64"
IUSE="test"
RESTRICT="fetch mirror !test? ( test )"

DEPEND="
	dev-cpp/yaml-cpp:=
	>=dev-qt/qtbase-6.4:6[gui,network,sql,sqlite,widgets]
	>=net-libs/libssh-0.11:=[sftp]
	>=x11-libs/qtermwidget-2:=
"
RDEPEND="${DEPEND}
	net-misc/openssh
"
BDEPEND="test? ( net-misc/openssh )"

src_configure() {
	local mycmakeargs=(
		-DBUILD_TESTING=$(usex test)
	)
	cmake_src_configure
}

src_test() {
	# OpenSSH rejects authorized_keys below group-writable Portage workdirs.
	# These three fixtures also require a login shell for the test user.
	cmake_src_test -E '^(sftp|control|mcp)-loopback$'
}

src_install() {
	cmake_src_install

	# Qt resolves the launcher symlink and looks for plugins beside the binary.
	dodir /usr/libexec/${PN}
	mv "${ED}"/usr/bin/{most-terminal,credential-providers,profile-sync} \
		"${ED}/usr/libexec/${PN}/" || die
	dosym -r /usr/libexec/${PN}/most-terminal /usr/bin/most-terminal

	newicon -s 1024 assets/icon.png ${PN}.png
	make_desktop_entry most-terminal "MOST Terminal" ${PN} "Network;RemoteAccess;"
	dodoc -r SECURITY.md docs
}

pkg_postinst() {
	xdg_pkg_postinst
	optfeature "Telnet connections" net-misc/telnet-bsd
}
