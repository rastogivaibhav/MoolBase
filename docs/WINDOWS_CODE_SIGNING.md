# Windows Authenticode signing plan for 0.4.6

The released 0.4.5 Windows wheel passed Windows CI, but one workstation blocked
its unsigned native executable in Smart App Control. The observed policy was
Microsoft's VerifiedAndReputableDesktop policy
(`0283ac0f-fff1-49ae-ada1-8a933130cad6`).
[Policy reference](https://learn.microsoft.com/en-us/windows/security/application-security/application-control/app-control-for-business/operations/inbox-appcontrol-policies).

PyPI publication attestations establish package provenance; Windows requires
a trusted Authenticode signature or acceptable application reputation.
[Microsoft signing requirements](https://learn.microsoft.com/en-us/windows/apps/develop/smart-app-control/code-signing-for-smart-app-control).
Keep Smart App Control enabled. No signing credential is configured for this
repository as of 0.4.5.

## Provider selection

| Option | Assessment |
| --- | --- |
| [SignPath Foundation](https://signpath.org/) | First option to investigate for Apache-licensed public MoolBase. Free for accepted OSS projects; the Foundation is the certificate publisher. Review its [terms](https://signpath.org/terms), MFA, maintainer approval and release attribution requirements before applying. |
| [SSL.com eSigner](https://www.ssl.com/products/software-integrity/signing-service/) | Publicly trusted commercial certificate with cloud HSM and CI support. Confirm applicant eligibility, OV/IV certificate and signing service pricing. |
| [DigiCert KeyLocker](https://docs.digicert.com/en/digicert-keylocker/overview/licensing.html) | Commercial cloud signing alternative. Confirm applicant eligibility and total annual cost. |
| [Azure Artifact Signing](https://learn.microsoft.com/en-us/azure/artifact-signing/quickstart) | CI-friendly Public Trust option where eligible; India's organizations are not currently on the published supported-country list. Private Trust is unsuitable for public distribution. |

An OV/IV certificate from a trusted provider may suffice for this executable.
An EV certificate is unnecessary unless another distribution requirement calls
for it. Identity validation and provider approval are prerequisites.
[Microsoft code-signing options](https://learn.microsoft.com/en-us/windows/apps/package-and-deploy/code-signing-options).

## Release integration

1. Obtain provider approval and a public-trust signing identity. Keep the
   private key in its managed HSM. Restrict signing to reviewed release builds
   and a protected GitHub environment.
2. Build the Windows wheel and unpack it. Sign the actual
   `moolbase_installer/moolbase_local.exe` with Authenticode and a trusted
   timestamp. The SignPath [GitHub integration](https://docs.signpath.io/trusted-build-systems/github)
   supports separate signing requests and artifact retrieval.
3. Repack the wheel with regenerated Python RECORD hashes, verify the executable
   signature, run `twine check`, then install and test that exact signed wheel.
4. Gate PyPI publication behind all platform tests, signed-wheel hash
   verification, and a Windows Smart App Control smoke test. Keep PyPI Trusted
   Publishing and wheel attestations.

Check the signature on a Windows test machine before publishing:

```powershell
Get-AuthenticodeSignature .\moolbase_local.exe
signtool verify /pa /v .\moolbase_local.exe
```

The signer must be trusted, the signature valid, and the native executable
must launch under the target policy. Test a fresh installation and the
reasoning/ModelWorld regression while the policy remains enforced.

0.4.5 is already published and immutable. The signed package will need a new
version. No provider account, certificate, paid service or signing
credentials has been created by this plan.
